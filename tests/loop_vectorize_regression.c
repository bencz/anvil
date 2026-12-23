/* Loop vectorizer contracts: a counted unit-stride loop gets a vector copy
 * on every target whose vector costs accept it, stays scalar where policy or
 * shape forbids it, and allocation failure at any point leaves valid IR. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_analysis.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    VECTORIZED,       /* f32: c[i] = a[i] * k + b[i] */
    INTEGER,          /* i32: c[i] = (a[i] ^ b[i]) + 5 */
    UNIFORM_SHIFT,    /* i32: c[i] = a[i] >> k (arithmetic) */
    SELECT_MAX,       /* i32: c[i] = a[i] > b[i] ? a[i] : b[i] */
    SUM,              /* i32: s += a[i], returned through c[0] */
    NO_FP_POLICY,
    VOLATILE_LOAD,
    INDEX_AS_VALUE,
    SHORT_TRIP,       /* three iterations: the cost model keeps it scalar */
    MODE_COUNT
};

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;      /* 0: the architecture's default */
    const char *expected[5][2]; /* VECTORIZED, INTEGER, UNIFORM_SHIFT, SELECT_MAX, SUM */
} target_case_t;

static const target_case_t targets[] = {
    {ANVIL_ARCH_X86_64, 0, {{"mulps", "shufps"}, {"pxor", "paddd"}, {"psrad", "movd"}, {"pcmpgtd", "pandn"}, {"paddd", "pshufd $0x4e"}}},
    /* i386 shares the SSE table and printer with x86-64 (SSE2 CPUs). */
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, {{"mulps", "shufps"}, {"pxor", "paddd"}, {"psrad", "movd"}, {"pcmpgtd", "pandn"}, {"paddd", "pshufd $0x4e"}}},
    /* AVX2: 256-bit lanes, VEX forms. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL,
     {{"vbroadcastss", "%ymm"}, {"vpxor %ymm", "vpaddd"}, {"vpsrad %xmm", "vmovd"}, {"vpcmpgtd %ymm", "vpblendvb %ymm"}, {"vextracti128", "vpaddd"}}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL,
     {{"vbroadcastss", "%ymm"}, {"vpxor %ymm", "vpaddd"}, {"vpsrad %xmm", "vmovd"}, {"vpcmpgtd %ymm", "vpblendvb %ymm"}, {"vextracti128", "vpaddd"}}},
    {ANVIL_ARCH_ARM64, 0, {{"fmul v", "dup v"}, {"eor v", "add v"}, {"sshl v", "neg v"}, {"cmgt v", ".16b"}, {"add v", "addv"}}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, {{"xvmulsp", "xxspltw"}, {"vxor", "vadduwm"}, {"vsraw", "mtvsrwz"}, {"vcmpgtsw", "xxsel"}, {"vadduwm", "vsldoi"}}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, {{"xvmulsp", "xxspltw"}, {"vxor", "vadduwm"}, {"vsraw", "mtvsrwz"}, {"vcmpgtsw", "xxsel"}, {"vadduwm", "vsldoi"}}},
};

static bool vectorizes(unsigned mode)
{
    return mode == VECTORIZED || mode == INTEGER || mode == UNIFORM_SHIFT || mode == SELECT_MAX || mode == SUM;
}

static bool run_case(const target_case_t *target, unsigned mode, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "loop_vectorize");
    bool integer = mode == INTEGER || mode == UNIFORM_SHIFT || mode == SELECT_MAX || mode == SUM;
    anvil_type_t *element = integer ? anvil_type_i32(ctx) : anvil_type_f32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *index_type = anvil_type_i32(ctx);
    anvil_type_t *params[] = {pointer, pointer, pointer, element, index_type};
    anvil_type_t *type = anvil_type_func(ctx, anvil_type_void(ctx), params, 5, false);
    anvil_func_t *func = anvil_func_create(module, "fma_loop", type, ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_vectorization(func, mode != NO_FP_POLICY);
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_block_t *exit = anvil_block_create(func, "exit");

    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);

    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, index_type, "i");
    anvil_value_t *total = mode == SUM ? anvil_build_phi(ctx, element, "total") : NULL;
    anvil_value_t *limit = mode == SHORT_TRIP ? anvil_const_i32(ctx, 3) : anvil_func_get_param(func, 4);
    anvil_value_t *more = anvil_build_cmp_lt(ctx, index, limit, "more");
    anvil_build_br_cond(ctx, more, body, exit);

    anvil_set_insert_point(ctx, body);
    anvil_memory_access_t access = {.is_volatile = mode == VOLATILE_LOAD};
    anvil_value_t *a_address = anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "a.address");
    anvil_value_t *b_address = anvil_build_gep(ctx, element, anvil_func_get_param(func, 1), &index, 1, "b.address");
    anvil_value_t *c_address = anvil_build_gep(ctx, element, anvil_func_get_param(func, 2), &index, 1, "c.address");
    anvil_value_t *a = anvil_build_load_ex(ctx, element, a_address, &access, "a");
    anvil_value_t *b = mode == INDEX_AS_VALUE ? anvil_build_sitofp(ctx, index, element, "b")
                                               : anvil_build_load(ctx, element, b_address, "b");
    anvil_value_t *k = anvil_func_get_param(func, 3);
    anvil_value_t *sum;
    if (mode == INTEGER)
        sum = anvil_build_add(ctx, anvil_build_xor(ctx, a, b, "mixed"), anvil_const_i32(ctx, 5), "sum");
    else if (mode == UNIFORM_SHIFT)
        sum = anvil_build_sar(ctx, a, k, "sum");
    else if (mode == SELECT_MAX)
        sum = anvil_build_select(ctx, anvil_build_cmp_gt(ctx, a, b, "greater"), a, b, "sum");
    else if (mode == SUM)
        sum = anvil_build_add(ctx, total, a, "sum");
    else
        sum = anvil_build_fadd(ctx, anvil_build_fmul(ctx, a, k, "product"), b, "sum");
    if (mode != SUM)
        anvil_build_store(ctx, sum, c_address);
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    if (total) {
        anvil_phi_add_incoming(total, anvil_const_i32(ctx, 5), func->entry);
        anvil_phi_add_incoming(total, sum, body);
    }

    anvil_set_insert_point(ctx, exit);
    if (total)
        anvil_build_store(ctx, total, anvil_func_get_param(func, 2));
    anvil_build_ret_void(ctx);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);

    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= status == (vectorizes(mode) ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED);
        /* A second run leaves the vector loop and the scalar remainder alone. */
        valid &= anvil_pass_loop_vectorize(func) == ANVIL_PASS_RUN_UNCHANGED;
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        if (vectorizes(mode))
            valid &= assembly && strstr(assembly, target->expected[mode][0]) && strstr(assembly, target->expected[mode][1]);
        free(assembly);
    }

    if (!valid) {
        fprintf(stderr, "loop vectorize failure: arch=%d mode=%u allowance=%zu status=%d error=%s context=%s\n", (int)target->arch, mode,
                allowance, status, error, anvil_ctx_get_error(ctx));
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* for (i = 0; i < n; i++) if (a[i] == k) return i; return -1;  A search
 * loop: the vector loop tests a whole vector for the exit, and the scalar
 * loop finds the element.  One vector loop, the stream's alignment tested
 * once: an early exit reads vectors of at most the fault granularity, and
 * no narrower width is left for an epilogue. */
/* In the order of targets[]. */
static const char *const search_expected[][2] = {
    {"pcmpeqd", "pmovmskb"}, {"pcmpeqd", "pmovmskb"}, {"vpcmpeqd", "vpmovmskb"}, {"vpcmpeqd", "vpmovmskb"}, {"cmeq v", "umaxv"}, {"vcmpequw", "sradi"}, {"vcmpequw", "sradi"},
};

static bool run_search_case(size_t target_index, size_t allowance, bool *completed)
{
    const target_case_t *target = &targets[target_index];
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "search");
    anvil_type_t *element = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), element, element};
    anvil_func_t *func = anvil_func_create(module, "search", anvil_type_func(ctx, element, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body");
    anvil_block_t *latch = anvil_block_create(func, "latch");
    anvil_block_t *found = anvil_block_create(func, "found");
    anvil_block_t *missing = anvil_block_create(func, "missing");

    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, element, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 2), "more"), body, missing);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *address = anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "address");
    anvil_value_t *value = anvil_build_load(ctx, element, address, "value");
    anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, value, anvil_func_get_param(func, 1), "hit"), found, latch);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, latch);
    anvil_set_insert_point(ctx, found);
    anvil_build_ret(ctx, index);
    anvil_set_insert_point(ctx, missing);
    anvil_build_ret(ctx, anvil_const_i32(ctx, -1));

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);

    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        valid &= block->remainder_checked == NULL;
    size_t vector_loops = 0, alignment_tests = 0;
    if (*completed) {
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            vector_loops += strncmp(block->name, "vec.exit", 8) == 0;
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                alignment_tests += instr->op == ANVIL_OP_PTRTOINT;
        }
        valid &= status == ANVIL_PASS_RUN_CHANGED && vector_loops == 1 && alignment_tests == 1;
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                 strstr(assembly, search_expected[target_index][0]) && strstr(assembly, search_expected[target_index][1]);
        free(assembly);
    }
    if (!valid) {
        fprintf(stderr, "search vectorize failure: arch=%d allowance=%zu status=%d loops=%zu alignment=%zu error=%s\n", (int)target->arch, allowance, status,
                vector_loops, alignment_tests, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* const char *p = s; while (*p) p++; return p - s;  An open search: no
 * bound, one stream read through a pointer.  The pointer becomes s + i and
 * the loop reads aligned vectors (the first one's lanes before s masked
 * off) until one holds the terminator.  Allocation failure at any point
 * leaves valid IR. */
static const char *const open_search_expected[][2] = {
    {"pcmpeqb", "pmovmskb"}, {"pcmpeqb", "pmovmskb"}, {"vpcmpeqb", "vpmovmskb"}, {"vpcmpeqb", "vpmovmskb"}, {"cmeq v", "umaxv"}, {"vcmpequb", "vand"}, {"vcmpequb", "vand"},
};

static bool run_open_search_case(size_t target_index, size_t allowance, bool *completed)
{
    const target_case_t *target = &targets[target_index];
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "open_search");
    unsigned file = anvil_module_add_debug_file(module, "search.c", NULL);
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    anvil_type_t *i8 = anvil_type_i8(ctx), *p8 = anvil_type_ptr(ctx, i8);
    anvil_type_t *word = arch->ptr_size == 8 ? anvil_type_i64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = {p8};
    anvil_func_t *func = anvil_func_create(module, "length", anvil_type_func(ctx, word, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header");
    anvil_block_t *latch = anvil_block_create(func, "latch");
    anvil_block_t *done = anvil_block_create(func, "done");

    anvil_set_insert_point(ctx, func->entry);
    anvil_set_debug_loc(ctx, file, 1, 1);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_set_debug_loc(ctx, file, 2, 1);
    anvil_value_t *p = anvil_build_phi(ctx, p8, "p");
    anvil_value_t *c = anvil_build_load(ctx, i8, p, "c");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, c, anvil_const_i8(ctx, 0), "more"), latch, done);
    anvil_set_insert_point(ctx, latch);
    anvil_value_t *one = anvil_const_i32(ctx, 1);
    anvil_value_t *next = anvil_build_gep(ctx, i8, p, &one, 1, "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(p, anvil_func_get_param(func, 0), func->entry);
    anvil_phi_add_incoming(p, next, latch);
    anvil_set_insert_point(ctx, done);
    anvil_value_t *end = anvil_build_ptrtoint(ctx, p, word, "end");
    anvil_value_t *begin = anvil_build_ptrtoint(ctx, anvil_func_get_param(func, 0), word, "begin");
    anvil_build_ret(ctx, anvil_build_sub(ctx, end, begin, "length"));
    anvil_clear_debug_loc(ctx);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);

    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= status == ANVIL_PASS_RUN_CHANGED;
        /* Every instruction the vectorizer made has a location. */
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                valid &= instr->op == ANVIL_OP_PHI || anvil_debug_loc_known(instr->loc);
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                 strstr(assembly, open_search_expected[target_index][0]) && strstr(assembly, open_search_expected[target_index][1]);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
    if (!valid) {
        fprintf(stderr, "open search vectorize failure: arch=%d allowance=%zu status=%d error=%s\n", (int)target->arch, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* int s = 5; for (i = 0; i < n; i++) s += ext(a[i]);  A sum of narrow
 * elements into a wider accumulator accumulates the lanes into wider ones
 * with the target's widening form (or stays scalar where it has none). */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    bool sign;
    unsigned element_bits, accumulator_bits;
    const char *expected;   /* NULL: stays scalar */
} accumulate_case_t;

static const accumulate_case_t accumulate_cases[] = {
    {ANVIL_ARCH_X86_64, 0, false, 8, 32, "psadbw"},
    {ANVIL_ARCH_X86_64, 0, false, 8, 64, "paddq"},
    {ANVIL_ARCH_X86_64, 0, true, 16, 32, "pmaddwd"},
    {ANVIL_ARCH_X86_64, 0, false, 16, 32, "psrld"},
    {ANVIL_ARCH_X86_64, 0, true, 8, 32, NULL},           /* pmaddubsw needs SSSE3 */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, true, 8, 32, "pmaddubsw"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, false, 8, 32, "psadbw"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, true, 16, 32, "pmaddwd"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, false, 8, 32, NULL},    /* no SSE2: no vector registers */
    /* 64-bit sums: SSE4.1 extends dwords with pmovsxdq/pmovzxdq, SSE2
     * interleaves them with their sign masks (or zero); i386 has no 64-bit
     * reduction (a register pair). */
    {ANVIL_ARCH_X86_64, 0, true, 32, 64, "punpckhdq"},
    {ANVIL_ARCH_X86_64, 0, false, 32, 64, "punpckhdq"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, true, 32, 64, "pmovsxdq"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, false, 32, 64, "pmovzxdq"},
    {ANVIL_ARCH_X86_64, 0, true, 16, 64, "pmaddwd"},
    {ANVIL_ARCH_X86_64, 0, false, 16, 64, "psrad"},
    {ANVIL_ARCH_X86_64, 0, true, 8, 64, NULL},           /* pmaddubsw needs SSSE3 */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_CORE2, true, 8, 64, "pmaddubsw"},
    {ANVIL_ARCH_X86_64, 0, true, 8, 16, "psraw"},
    {ANVIL_ARCH_X86_64, 0, false, 8, 16, "psrlw"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, true, 32, 64, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, true, 8, 16, "psraw"},
    {ANVIL_ARCH_ARM64, 0, false, 8, 32, "uadalp v"},
    {ANVIL_ARCH_ARM64, 0, true, 16, 64, "sadalp v"},
    {ANVIL_ARCH_ARM64, 0, true, 32, 64, "sadalp v"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, false, 8, 32, "vsum4ubs"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, true, 16, 32, "vsum4shs"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, false, 16, 32, "vmulouh"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, true, 8, 16, "vmulosb"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, false, 8, 16, "vmuleub"},
    /* Doublewords (POWER8): words unpacked with their signs or merged with
     * zero; POWER7 has no doubleword adds, ppc32 no 64-bit reduction. */
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, true, 32, 64, "vupklsw"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, false, 32, 64, "vmrglw"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, false, 16, 64, "vupkhsw"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, true, 8, 64, "vsum4sbs"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, false, 8, 64, "vsum4ubs"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, true, 16, 64, "vsum4shs"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, false, 32, 64, "vmrglw"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, true, 32, 64, "vupkhsw"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, true, 32, 64, NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8, true, 32, 64, NULL},
};

static anvil_type_t *integer_type(anvil_ctx_t *ctx, unsigned bits, bool sign)
{
    switch (bits) {
    case 8: return sign ? anvil_type_i8(ctx) : anvil_type_u8(ctx);
    case 16: return sign ? anvil_type_i16(ctx) : anvil_type_u16(ctx);
    case 32: return sign ? anvil_type_i32(ctx) : anvil_type_u32(ctx);
    default: return sign ? anvil_type_i64(ctx) : anvil_type_u64(ctx);
    }
}

static bool run_accumulate_case(const accumulate_case_t *test, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "accumulate");
    anvil_type_t *element = integer_type(ctx, test->element_bits, test->sign);
    anvil_type_t *wide = integer_type(ctx, test->accumulator_bits, true), *index_type = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), index_type};
    anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, wide, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, index_type, "i"), *total = anvil_build_phi(ctx, wide, "total");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *address = anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "address");
    anvil_value_t *lane = anvil_build_load(ctx, element, address, "lane");
    anvil_value_t *widened = test->sign ? anvil_build_sext(ctx, lane, wide, "widened") : anvil_build_zext(ctx, lane, wide, "widened");
    anvil_value_t *sum = anvil_build_add(ctx, total, widened, "sum");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_value_t *start = test->accumulator_bits == 64 ? anvil_const_i64(ctx, 5) : test->accumulator_bits == 16 ? anvil_const_i16(ctx, 5) : anvil_const_i32(ctx, 5);
    anvil_phi_add_incoming(total, start, func->entry);
    anvil_phi_add_incoming(total, sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, total);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= status == (test->expected ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED);
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && (!test->expected || (assembly && strstr(assembly, test->expected)));
        free(assembly);
    }
    if (!valid) {
        fprintf(stderr, "accumulate failure: arch=%d bits=%u->%u sign=%d allowance=%zu status=%d error=%s\n", (int)test->arch, test->element_bits,
                test->accumulator_bits, test->sign, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* count += a[i] > 0 (a zero extension of the compare): lanes subtract
 * the mask (all ones where the compare holds), on every target with
 * integer lanes; allocation failure leaves valid IR. */
static bool run_count_case(size_t target_index, size_t allowance, bool *completed)
{
    const target_case_t *target = &targets[target_index];
    static const char *const masked[] = {"psubd", "psubd", "vpsubd", "vpsubd", "sub v", "vsubuwm", "vsubuwm"};
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "count");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *count = anvil_build_phi(ctx, i32, "count");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *lane = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &index, 1, "address"), "lane");
    anvil_value_t *positive = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, lane, anvil_const_i32(ctx, 0), "positive"), i32, "bit");
    anvil_value_t *next_count = anvil_build_add(ctx, count, positive, "counted");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(count, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(count, next_count, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, count);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= status == ANVIL_PASS_RUN_CHANGED;
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, target->expected[3][0]) &&
                 strstr(assembly, masked[target_index]);
        free(assembly);
    }
    if (!valid) {
        fprintf(stderr, "count failure: arch=%d allowance=%zu status=%d error=%s\n", (int)target->arch, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Without vector lanes (S/390) the count stays scalar and its zero
 * extension is unchanged: the pass reports nothing done. */
/* c[i] = a[i] > b[i] ? a[i] : b[i] over f32 vectorizes where the function
 * does not read the FP environment, and stays scalar where it does: lane
 * compares raise the invalid exception on a quiet NaN on some targets, the
 * scalar ones there print quiet compares. */
static bool run_fp_compare_case(const target_case_t *target, bool accessed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "fp_compare");
    anvil_type_t *f32 = anvil_type_f32(ctx), *pointer = anvil_type_ptr(ctx, f32), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {pointer, pointer, pointer, i32};
    anvil_func_t *func = anvil_func_create(module, "larger", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_vectorization(func, true);
    anvil_func_set_fp_environment_access(func, accessed);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 3), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *a = anvil_build_load(ctx, f32, anvil_build_gep(ctx, f32, anvil_func_get_param(func, 0), &index, 1, "a.address"), "a");
    anvil_value_t *b = anvil_build_load(ctx, f32, anvil_build_gep(ctx, f32, anvil_func_get_param(func, 1), &index, 1, "b.address"), "b");
    anvil_value_t *larger = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, b, "greater"), a, b, "larger");
    anvil_build_store(ctx, larger, anvil_build_gep(ctx, f32, anvil_func_get_param(func, 2), &index, 1, "c.address"));
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    char error[256] = {0};
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, error, sizeof(error)) && status == (accessed ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED) &&
                 anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    free(assembly);
    if (!valid)
        fprintf(stderr, "loop vectorize FP compare failure: arch=%d accessed=%d status=%d error=%s\n", (int)target->arch, accessed, status, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static bool run_scalar_count_case(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S390, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "count");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_func_t *func = anvil_func_create(module, "count", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *count = anvil_build_phi(ctx, i32, "count");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *lane = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &index, 1, "address"), "lane");
    anvil_value_t *positive = anvil_build_zext(ctx, anvil_build_cmp_gt(ctx, lane, anvil_const_i32(ctx, 0), "positive"), i32, "bit");
    anvil_value_t *next_count = anvil_build_add(ctx, count, positive, "counted");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(count, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(count, next_count, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, count);
    char error[256] = {0};
    bool valid = anvil_pass_loop_vectorize(func) == ANVIL_PASS_RUN_UNCHANGED && positive->data.instr->op == ANVIL_OP_ZEXT &&
                 positive->data.instr->num_operands == 1 && anvil_func_verify(func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "scalar count failure: %s\n", error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

static const anvil_backend_ops_t *count_base_ops;
static anvil_backend_ops_t count_priced_ops;
static unsigned count_scalar_price, count_lane_price;

/* The target's prices, the 32-bit population count's replaced: on single
 * values by count_scalar_price (0: none), on lanes by count_lane_price. */
static unsigned count_priced_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type, anvil_vector_shape_t shape)
{
    unsigned cost = count_base_ops->vector_operation_cost(be, operation, type, shape);
    if (operation != ANVIL_OP_CTPOP || !type)
        return cost;
    if (shape == ANVIL_VECTOR_SHAPE_SCALAR && anvil_type_bit_width(type) == 32)
        return count_scalar_price;
    if (shape == ANVIL_VECTOR_SHAPE_LANES && cost && type->kind == ANVIL_TYPE_VECTOR && anvil_type_bit_width(type->data.vector.element) == 32)
        return count_lane_price;
    return cost;
}

/* a[i] = ctpop(a[i]) on 32-bit lanes priced dear: the loop vectorizes only
 * where the scalar count costs more, as the route it lowers by (the SWAR
 * sum where no instruction is priced), not 1 for an unpriced count. */
static bool run_count_price_case(unsigned scalar_price, unsigned lane_price, bool expect_vector)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    count_base_ops = ctx->backend->ops;
    count_priced_ops = *count_base_ops;
    count_priced_ops.vector_operation_cost = count_priced_cost;
    ctx->backend->ops = &count_priced_ops;
    count_scalar_price = scalar_price;
    count_lane_price = lane_price;
    anvil_module_t *module = anvil_module_create(ctx, "counts");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, u32), u32};
    anvil_func_t *func = anvil_func_create(module, "counts", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, u32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_ult(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *address = anvil_build_gep(ctx, u32, anvil_func_get_param(func, 0), &index, 1, "address");
    anvil_build_store(ctx, anvil_build_ctpop(ctx, anvil_build_load(ctx, u32, address, "lane"), "count"), address);
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_u32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_u32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    anvil_pass_result_t result = anvil_pass_loop_vectorize(func);
    char error[256] = {0};
    bool valid = result != ANVIL_PASS_RUN_ERROR && (result == ANVIL_PASS_RUN_CHANGED) == expect_vector && anvil_func_verify(func, error, sizeof(error));
    if (!valid)
        fprintf(stderr, "count price failure: scalar=%u lanes=%u result=%d %s\n", scalar_price, lane_price, (int)result, error);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* c[i] = clamp(ext(a[i]) op ext(b[i])) to the lanes' range becomes one
 * saturating lane operation; a clamp to another bound is no saturation:
 * the lanes widen, add, compare and narrow back (mixed widths). */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned bits;
    bool sign, subtract;
    int64_t high_bound;     /* the upper clamp's constant (lanes' maximum, or another) */
    const char *expected;   /* NULL: stays scalar */
} saturate_case_t;

static const saturate_case_t saturate_cases[] = {
    {ANVIL_ARCH_X86_64, 0, 8, false, false, 255, "paddusb"},
    {ANVIL_ARCH_X86_64, 0, 16, false, true, 0, "psubusw"},
    {ANVIL_ARCH_X86_64, 0, 16, true, false, 32767, "paddsw"},
    {ANVIL_ARCH_X86_64, 0, 8, false, false, 254, "packuswb"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 16, false, true, 0, "psubusw"},
    {ANVIL_ARCH_ARM64, 0, 8, true, true, 127, "sqsub v"},
    {ANVIL_ARCH_ARM64, 0, 16, false, false, 65535, "uqadd v"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 8, false, true, 0, "vsububs"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, 16, true, false, 32767, "vaddshs"},
};

static bool run_saturate_case(const saturate_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "saturate");
    anvil_type_t *element = integer_type(ctx, test->bits, test->sign), *wide = anvil_type_i32(ctx), *index_type = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *params[] = {pointer, pointer, pointer, index_type};
    anvil_func_t *func = anvil_func_create(module, "clamp", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, index_type, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 3), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *lanes[2];
    for (size_t side = 0; side < 2; side++) {
        anvil_value_t *address = anvil_build_gep(ctx, element, anvil_func_get_param(func, (unsigned)side), &index, 1, "address");
        anvil_value_t *lane = anvil_build_load(ctx, element, address, "lane");
        lanes[side] = test->sign ? anvil_build_sext(ctx, lane, wide, "widened") : anvil_build_zext(ctx, lane, wide, "widened");
    }
    anvil_value_t *value = test->subtract ? anvil_build_sub(ctx, lanes[0], lanes[1], "difference") : anvil_build_add(ctx, lanes[0], lanes[1], "sum");
    int64_t low = test->sign ? -(INT64_C(1) << (test->bits - 1)) : 0;
    /* min(value, high), then max(value, low) where a bound is needed. */
    if (test->sign || !test->subtract) {
        anvil_value_t *high = anvil_const_i32(ctx, (int32_t)test->high_bound);
        value = anvil_build_select(ctx, anvil_build_cmp_gt(ctx, value, high, "above"), high, value, "high");
    }
    if (test->sign || test->subtract) {
        anvil_value_t *floor = anvil_const_i32(ctx, (int32_t)low);
        value = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, value, floor, "below"), floor, value, "low");
    }
    anvil_value_t *address = anvil_build_gep(ctx, element, anvil_func_get_param(func, 2), &index, 1, "out");
    anvil_build_store(ctx, anvil_build_trunc(ctx, value, element, "narrow"), address);
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    char error[256] = {0};
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, error, sizeof(error)) && status == (test->expected ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED) &&
                 anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && (!test->expected || (assembly && strstr(assembly, test->expected)));
    if (!valid) {
        fprintf(stderr, "saturate failure: arch=%d bits=%u sign=%d subtract=%d status=%d error=%s\n%s\n", (int)test->arch, test->bits, test->sign,
                test->subtract, status, error, assembly ? assembly : "");
        anvil_dump_module(stderr, module);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* d[i] = |a[i]|: the absolute value of the lanes (ABS), of i32 elements
 * and i64 directly and of narrow ones widened to i32 as C promotes them, where
 * the target has the lane form or the sequence that replaces it (an
 * arithmetic shift or a signed compare with zero for the sign mask, x86
 * before SSSE3 and AVX-512).  The absolute value of a zero-extended lane is
 * no lane operation (its sign is not the lane's): it stays scalar, as it
 * does without either form. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned bits;
    bool zero_extend;
    const char *expected;   /* NULL: stays scalar */
} abs_case_t;

static const abs_case_t abs_cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 8, false, "pabsb"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 16, false, "pabsw"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, false, "pabsd"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 16, true, NULL},
    {ANVIL_ARCH_X86_64, 0, 16, false, "psraw"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 32, false, "psrad"},
    {ANVIL_ARCH_ARM64, 0, 8, false, "abs v"},
    {ANVIL_ARCH_ARM64, 0, 32, false, "abs v"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 16, false, "vmaxsh"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 32, false, "vmaxsw"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, 8, false, "vmaxsb"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 64, false, "vmaxsd"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER7, 64, false, NULL},
    {ANVIL_ARCH_ARM64, 0, 64, false, "abs v"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 64, false, "pcmpgtq"},
};

static bool run_abs_case(const abs_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "absolute");
    anvil_type_t *element = integer_type(ctx, test->bits, true), *wide = anvil_type_i32(ctx), *index_type = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *params[] = {pointer, pointer, index_type};
    anvil_func_t *func = anvil_func_create(module, "absolute", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, index_type, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *lane = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "address"), "lane");
    anvil_value_t *value;
    if (test->bits >= 32) {
        value = anvil_build_abs(ctx, lane, "absolute");
    } else {
        anvil_value_t *widened = test->zero_extend ? anvil_build_zext(ctx, lane, wide, "widened") : anvil_build_sext(ctx, lane, wide, "widened");
        value = anvil_build_trunc(ctx, anvil_build_abs(ctx, widened, "absolute"), element, "narrow");
    }
    anvil_build_store(ctx, value, anvil_build_gep(ctx, element, anvil_func_get_param(func, 1), &index, 1, "out"));
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    char error[256] = {0};
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, error, sizeof(error)) && status == (test->expected ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED) &&
                 anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && (!test->expected || (assembly && strstr(assembly, test->expected)));
    if (!valid) {
        fprintf(stderr, "abs failure: arch=%d bits=%u zext=%d status=%d error=%s\n%s\n", (int)test->arch, test->bits, test->zero_extend, status, error,
                assembly ? assembly : "");
        anvil_dump_module(stderr, module);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* x * y + z contracts into one FMA only with the policy and where the
 * target has it (x86-64: FMA3; ARM64 and PowerPC always), on `cpu` less
 * the features `disabled`. */
static bool run_contract_case(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_cpu_features_t disabled, bool policy, const char *expected)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    if (disabled)
        anvil_ctx_disable_feature(ctx, disabled);
    anvil_module_t *module = anvil_module_create(ctx, "contract");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {f64, f64, f64};
    anvil_func_t *func = anvil_func_create(module, "multiply_add", anvil_type_func(ctx, f64, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_contraction(func, policy);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *product = anvil_build_fmul(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "product");
    anvil_build_ret(ctx, anvil_build_fadd(ctx, product, anvil_func_get_param(func, 2), "sum"));

    anvil_pass_result_t status = anvil_pass_strength_reduce(func);
    char *assembly = NULL;
    size_t length = 0;
    bool fused = func->entry->first && func->entry->first->op == ANVIL_OP_FMA;
    bool valid = anvil_func_verify(func, NULL, 0) && status != ANVIL_PASS_RUN_ERROR && fused == (expected != NULL) &&
                 anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && (!expected || (assembly && strstr(assembly, expected)));
    if (!valid)
        fprintf(stderr, "contract failure: arch=%d policy=%d expected=%s\n%s\n", (int)arch, policy, expected ? expected : "(none)",
                assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Whether `func` holds an `op` on vectors. */
static bool has_lanes(anvil_func_t *func, anvil_op_t op)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == op && instr->result && instr->result->type->kind == ANVIL_TYPE_VECTOR)
                return true;
        }
    }
    return false;
}

/* Whether `func` holds two loops, each with a preheader. */
static bool two_loops_with_preheaders(anvil_func_t *func)
{
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    if (!anvil_opt_cfg_build(func, &cfg))
        return false;
    if (!anvil_loop_analysis_build(&cfg, &loops)) {
        anvil_opt_cfg_destroy(&cfg);
        return false;
    }
    bool all = loops.count == 2;
    for (size_t loop = 0; loop < loops.count; loop++)
        all &= loops.loops[loop].preheader != SIZE_MAX;
    anvil_loop_analysis_destroy(&loops);
    anvil_opt_cfg_destroy(&cfg);
    return all;
}

/* How the second loop is entered: straight from the first loop's exit
 * test, through an empty block (the form a C front end leaves), or from
 * that test and from a guard in the entry block that skips the first loop
 * (the preheader made for the header's two outside predecessors takes a
 * PHI of j's starts, 0 or the first loop's final i). */
typedef enum { ADJACENT_DIRECT, ADJACENT_BETWEEN, ADJACENT_GUARDED, ADJACENT_SHAPES } adjacent_shape_t;

/* for (i < n) a[i] += 3; for (j < m) b[j] ^= 5;  The first loop's exit
 * test branches to the second loop's header (`shape`); its own limit keeps
 * the second loop alive where it starts from the first's final i.  simplify_cfg
 * leaves both loops a preheader, with allocation failure at any point
 * leaving valid IR and a second run changing nothing, and the pipeline
 * vectorizes both loops (`vectors`: on a CPU with vectors; without, it
 * only compiles them). */
static bool run_adjacent_case(const target_case_t *target, bool vectors, adjacent_shape_t shape, size_t allowance, bool *completed)
{
    bool between = shape == ADJACENT_BETWEEN, guarded = shape == ADJACENT_GUARDED;
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "adjacent");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = {pointer, pointer, i32, i32};
    anvil_func_t *func = anvil_func_create(module, "adjacent", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *first = anvil_block_create(func, "first"), *first_body = anvil_block_create(func, "first.body");
    anvil_block_t *gap = between ? anvil_block_create(func, "between") : NULL;
    anvil_block_t *second = anvil_block_create(func, "second"), *second_body = anvil_block_create(func, "second.body");
    anvil_block_t *exit = anvil_block_create(func, "exit");
    anvil_value_t *n = anvil_func_get_param(func, 2);

    anvil_set_insert_point(ctx, func->entry);
    if (guarded)
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, anvil_const_i32(ctx, 0), n, "some"), first, second);
    else
        anvil_build_br(ctx, first);
    anvil_set_insert_point(ctx, first);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), first_body, gap ? gap : second);
    anvil_set_insert_point(ctx, first_body);
    anvil_value_t *a = anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &i, 1, "a");
    anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, i32, a, "x"), anvil_const_i32(ctx, 3), "y"), a);
    anvil_value_t *i_next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i.next");
    anvil_build_br(ctx, first);
    anvil_phi_add_incoming(i, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(i, i_next, first_body);
    if (gap) {
        anvil_set_insert_point(ctx, gap);
        anvil_build_br(ctx, second);
    }
    anvil_set_insert_point(ctx, second);
    anvil_value_t *j = anvil_build_phi(ctx, i32, "j");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, j, anvil_func_get_param(func, 3), "more"), second_body, exit);
    anvil_set_insert_point(ctx, second_body);
    anvil_value_t *b = anvil_build_gep(ctx, i32, anvil_func_get_param(func, 1), &j, 1, "b");
    anvil_build_store(ctx, anvil_build_xor(ctx, anvil_build_load(ctx, i32, b, "u"), anvil_const_i32(ctx, 5), "v"), b);
    anvil_value_t *j_next = anvil_build_add(ctx, j, anvil_const_i32(ctx, 1), "j.next");
    anvil_build_br(ctx, second);
    anvil_phi_add_incoming(j, guarded ? i : anvil_const_i32(ctx, 0), gap ? gap : first);
    if (guarded)
        anvil_phi_add_incoming(j, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(j, j_next, second_body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_simplify_cfg(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);

    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        valid &= two_loops_with_preheaders(func) && anvil_pass_simplify_cfg(func) == ANVIL_PASS_RUN_UNCHANGED;
        valid &= anvil_module_optimize(module) == ANVIL_OK && anvil_func_verify(func, error, sizeof(error));
        valid &= !vectors || (has_lanes(func, ANVIL_OP_ADD) && has_lanes(func, ANVIL_OP_XOR));
        char *assembly = NULL;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
        free(assembly);
    }
    if (!valid) {
        fprintf(stderr, "adjacent loops failure: arch=%d shape=%d allowance=%zu status=%d error=%s context=%s\n", (int)target->arch, (int)shape,
                allowance, status, error, anvil_ctx_get_error(ctx));
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* if (c) *p = 1; while (*p) *p -= 1;  A loop without header PHIs entered
 * from two blocks: the preheader simplify_cfg makes holds only its branch,
 * and empty-block removal keeps it (removing it would leave the header two
 * outside predecessors again), with allocation failure at any point
 * leaving valid IR and a second run changing nothing. */
static bool run_memory_loop_case(anvil_arch_t arch, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "memory_loop");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_func_t *func = anvil_func_create(module, "memory_loop", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *set = anvil_block_create(func, "set"), *header = anvil_block_create(func, "header");
    anvil_block_t *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *p = anvil_func_get_param(func, 0);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, anvil_func_get_param(func, 1), anvil_const_i32(ctx, 0), "c"), set, header);
    anvil_set_insert_point(ctx, set);
    anvil_build_store(ctx, anvil_const_i32(ctx, 1), p);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *x = anvil_build_load(ctx, i32, p, "x");
    anvil_build_br_cond(ctx, anvil_build_cmp_ne(ctx, x, anvil_const_i32(ctx, 0), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_build_store(ctx, anvil_build_sub(ctx, x, anvil_const_i32(ctx, 1), "less"), p);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_simplify_cfg(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    if (*completed) {
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t loops;
        bool built = anvil_opt_cfg_build(func, &cfg);
        if (built && anvil_loop_analysis_build(&cfg, &loops)) {
            valid &= loops.count == 1 && loops.loops[0].preheader != SIZE_MAX;
            anvil_loop_analysis_destroy(&loops);
        } else {
            valid = false;
        }
        if (built)
            anvil_opt_cfg_destroy(&cfg);
        valid &= anvil_pass_simplify_cfg(func) == ANVIL_PASS_RUN_UNCHANGED && anvil_func_verify(func, error, sizeof(error));
    }
    if (!valid) {
        fprintf(stderr, "memory loop failure: arch=%d allowance=%zu status=%d error=%s\n", (int)arch, allowance, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

typedef enum {
    RESUMED,      /* i = j + 1: stays scalar */
    FRESH,        /* i = i + 1: vectorizes */
    RESUMED_WIDE, /* the search's index 64-bit, j = sext(i), i = trunc(j) + 1: stays scalar */
    CHUNKED,      /* a counted loop over halfwords, for (j = i; j < min(i + 64, n); j++) a[j]++, i = j: vectorizes */
    NESTED,       /* RESUMED in for (r = 0; r < 2; r++), i starting where the round before ended: stays scalar */
    RESUME_MODES
} resume_mode_t;

/* for (i = 0; i < n; i = j + 1 or i + 1) for (j = i; a[j] < k; j++);
 * An open search inside a loop.  Resuming where the previous search ended
 * (a partition's or a tokenizer's scans), its entries share one range and
 * each runs a few iterations: it stays scalar, whatever casts its index
 * takes.  Starting each search from the outer index stepped by itself, it
 * vectorizes, as does a counted loop over chunks resuming the previous
 * chunk's end, which its limit bounds.  Nested in rounds, the start's PHIs
 * form a cycle through the rounds' PHI, which the walk back to the search's
 * index must step past. */
static bool run_resumed_case(const target_case_t *target, resume_mode_t mode)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "resumed");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *index_type = mode == RESUMED_WIDE ? anvil_type_i64(ctx) : i32;
    /* Halfwords for the chunks: more lanes than the short count assumed
     * for a resumed search. */
    anvil_type_t *element = mode == CHUNKED ? anvil_type_i16(ctx) : i32;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), i32, i32};
    anvil_func_t *func = anvil_func_create(module, "scans", anvil_type_func(ctx, i32, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *outer = anvil_block_create(func, "outer"), *enter = anvil_block_create(func, "enter");
    anvil_block_t *scan = anvil_block_create(func, "scan"), *latch = anvil_block_create(func, "latch");
    anvil_block_t *found = anvil_block_create(func, "found"), *done = anvil_block_create(func, "done");
    anvil_block_t *rounds = mode == NESTED ? anvil_block_create(func, "rounds") : NULL;
    anvil_block_t *step = mode == NESTED ? anvil_block_create(func, "step") : NULL;
    anvil_block_t *finish = mode == NESTED ? anvil_block_create(func, "finish") : NULL;
    anvil_value_t *base = anvil_func_get_param(func, 0), *n = anvil_func_get_param(func, 1);
    anvil_value_t *round = NULL, *resumed = NULL;
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, rounds ? rounds : outer);
    if (rounds) {
        anvil_set_insert_point(ctx, rounds);
        round = anvil_build_phi(ctx, i32, "r");
        resumed = anvil_build_phi(ctx, i32, "p");
        anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, round, anvil_const_i32(ctx, 2), "again"), outer, finish);
    }
    anvil_set_insert_point(ctx, outer);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, n, "more"), enter, done);
    anvil_set_insert_point(ctx, enter);
    anvil_value_t *start = mode == RESUMED_WIDE ? anvil_build_sext(ctx, i, index_type, "start") : i;
    anvil_value_t *chunk = anvil_build_add(ctx, i, anvil_const_i32(ctx, 64), "chunk");
    anvil_value_t *end = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, chunk, n, "short"), chunk, n, "end");
    anvil_build_br(ctx, scan);
    anvil_set_insert_point(ctx, scan);
    anvil_value_t *j = anvil_build_phi(ctx, index_type, "j");
    anvil_value_t *at = mode == CHUNKED ? NULL : anvil_build_gep(ctx, i32, base, &j, 1, "at");
    anvil_value_t *x = at ? anvil_build_load(ctx, i32, at, "x") : NULL;
    anvil_value_t *stays = mode == CHUNKED ? anvil_build_cmp_lt(ctx, j, end, "inside") : anvil_build_cmp_lt(ctx, x, anvil_func_get_param(func, 2), "below");
    anvil_build_br_cond(ctx, stays, latch, found);
    anvil_set_insert_point(ctx, latch);
    if (mode == CHUNKED) {
        at = anvil_build_gep(ctx, element, base, &j, 1, "at");
        anvil_build_store(ctx, anvil_build_add(ctx, anvil_build_load(ctx, element, at, "y"), anvil_const_i16(ctx, 1), "z"), at);
    }
    anvil_value_t *j1 = anvil_build_add(ctx, j, mode == RESUMED_WIDE ? anvil_const_i64(ctx, 1) : anvil_const_i32(ctx, 1), "j1");
    anvil_build_br(ctx, scan);
    anvil_set_insert_point(ctx, found);
    anvil_value_t *last = mode == RESUMED_WIDE ? anvil_build_trunc(ctx, j, i32, "last") : j;
    anvil_value_t *next = mode == CHUNKED ? last : anvil_build_add(ctx, mode == FRESH ? i : last, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, outer);
    anvil_phi_add_incoming(i, resumed ? resumed : anvil_const_i32(ctx, 0), rounds ? rounds : func->entry);
    anvil_phi_add_incoming(i, next, found);
    anvil_phi_add_incoming(j, start, enter);
    anvil_phi_add_incoming(j, j1, latch);
    anvil_set_insert_point(ctx, done);
    if (rounds) {
        anvil_build_br(ctx, step);
        anvil_set_insert_point(ctx, step);
        anvil_value_t *round1 = anvil_build_add(ctx, round, anvil_const_i32(ctx, 1), "r1");
        anvil_build_br(ctx, rounds);
        anvil_phi_add_incoming(round, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(round, round1, step);
        anvil_phi_add_incoming(resumed, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(resumed, i, step);
        anvil_set_insert_point(ctx, finish);
    }
    anvil_build_ret(ctx, rounds ? resumed : i);

    bool vectorizes = mode == FRESH || mode == CHUNKED;
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error)) && status == (vectorizes ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED);
    if (!valid) {
        fprintf(stderr, "resumed search failure: arch=%d mode=%d status=%d error=%s\n", (int)target->arch, (int)mode, status, error);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* for (i = 0; test(i); i++) c[i] = a[i] + 5: the vector index's step
 * and the body copies' offsets (i + k * lanes) are exact (no-wrap) where
 * i < n bounds it (signed i32 and <, unsigned and u<) or the scalar step
 * is exact; under a wrapping i != n they may wrap.  With an early exit
 * (STEP_EXACT_NOT_EQUAL_EXIT: for (i = 0; i != n; i++) if (a[i] == 7)
 * return i, the scalar step exact) the step is exact, and there are no
 * copies whose offsets could pass the lane that leaves. */
typedef enum { STEP_SIGNED_BELOW, STEP_UNSIGNED_BELOW, STEP_NOT_EQUAL, STEP_EXACT_NOT_EQUAL, STEP_EXACT_NOT_EQUAL_EXIT, STEP_SHAPES } step_shape_t;

static bool run_index_step_case(const target_case_t *target, step_shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "index_step");
    anvil_type_t *element = anvil_type_i32(ctx), *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *index_type = shape == STEP_UNSIGNED_BELOW ? anvil_type_u32(ctx) : anvil_type_i32(ctx);
    anvil_type_t *params[] = {pointer, pointer, index_type};
    bool early_exit = shape == STEP_EXACT_NOT_EQUAL_EXIT;
    anvil_type_t *result_type = early_exit ? index_type : anvil_type_void(ctx);
    anvil_func_t *func = anvil_func_create(module, "step", anvil_type_func(ctx, result_type, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_block_t *latch = early_exit ? anvil_block_create(func, "latch") : body, *found = early_exit ? anvil_block_create(func, "found") : NULL;
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, index_type, "i"), *limit = anvil_func_get_param(func, 2);
    anvil_value_t *more = shape == STEP_SIGNED_BELOW ? anvil_build_cmp_lt(ctx, index, limit, "more")
                        : shape == STEP_UNSIGNED_BELOW ? anvil_build_cmp_ult(ctx, index, limit, "more")
                                                       : anvil_build_cmp_ne(ctx, index, limit, "more");
    anvil_build_br_cond(ctx, more, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *a = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "a.address"), "a");
    if (early_exit) {
        anvil_build_br_cond(ctx, anvil_build_cmp_eq(ctx, a, anvil_const_i32(ctx, 7), "hit"), found, latch);
        anvil_set_insert_point(ctx, found);
        anvil_build_ret(ctx, index);
        anvil_set_insert_point(ctx, latch);
    } else {
        anvil_build_store(ctx, anvil_build_add(ctx, a, anvil_const_i32(ctx, 5), "sum"),
                          anvil_build_gep(ctx, element, anvil_func_get_param(func, 1), &index, 1, "c.address"));
    }
    anvil_value_t *one = shape == STEP_UNSIGNED_BELOW ? anvil_const_u32(ctx, 1) : anvil_const_i32(ctx, 1);
    anvil_value_t *next = anvil_build_add(ctx, index, one, "next");
    anvil_set_no_wrap(next, shape == STEP_EXACT_NOT_EQUAL || early_exit);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, shape == STEP_UNSIGNED_BELOW ? anvil_const_u32(ctx, 0) : anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, latch);
    anvil_set_insert_point(ctx, exit);
    if (early_exit)
        anvil_build_ret(ctx, anvil_const_i32(ctx, -1));
    else
        anvil_build_ret_void(ctx);

    bool valid = anvil_pass_loop_vectorize(func) == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, NULL, 0);
    /* The vector index: the integer PHI of vec.header; its adds are the
     * step and the body copies' offsets. */
    const anvil_value_t *vector_index = NULL;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        if (block->name && strcmp(block->name, "vec.header") == 0 && block->first && block->first->op == ANVIL_OP_PHI &&
            anvil_type_is_integer(block->first->result->type))
            vector_index = block->first->result;
    bool exact = shape != STEP_NOT_EQUAL;
    size_t adds = 0, matching = 0;
    for (anvil_block_t *block = func->blocks; block && vector_index; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_ADD || instr->operands[0] != vector_index)
                continue;
            adds++;
            matching += instr->no_wrap == exact;
        }
    }
    valid = valid && adds > 0 && matching == adds && (!early_exit || adds == 1);
    if (!valid) {
        fprintf(stderr, "loop vectorize index step failure: arch=%d shape=%d: %zu of %zu index adds as expected\n", (int)target->arch, (int)shape,
                matching, adds);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* p = 1; for (i = 0; i < n; i++) p *= a[i]; return p (a wrapping product
 * of `bits`-bit lanes): a vector multiply per iteration and `reduce_mul`
 * after the loop where the target multiplies such lanes (the reduction's
 * combining steps in the assembly), else the loop stays scalar. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned bits;
    const char *reduction[2]; /* NULL: stays scalar */
} product_case_t;

static const product_case_t product_cases[] = {
    {ANVIL_ARCH_X86_64, 0, 16, {"pshuflw $0x55, %xmm15, %xmm14", "pmullw %xmm14, %xmm15"}},
    {ANVIL_ARCH_X86_64, 0, 32, {NULL, NULL}}, /* SSE2 has no 32-bit lane multiply */
    {ANVIL_ARCH_X86_64, 0, 8, {NULL, NULL}},  /* nor a byte one */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, {"vextracti128 $1, %ymm", "vpmulld %xmm14, %xmm15, %xmm15"}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 16, {"vextracti128 $1, %ymm", "vpshuflw $0x55, %xmm15, %xmm14"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 16, {"pshuflw $0x55, %xmm4, %xmm7", "pmullw %xmm7, %xmm4"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 32, {NULL, NULL}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 32, {"vextracti128 $1, %ymm", "vpmulld %xmm7, %xmm4, %xmm4"}},
    {ANVIL_ARCH_ARM64, 0, 8, {"ext v31.16b", "mul v31.16b, v31.16b, v30.16b"}},
    {ANVIL_ARCH_ARM64, 0, 16, {"ext v31.16b", "mul v31.8h, v31.8h, v30.8h"}},
    {ANVIL_ARCH_ARM64, 0, 32, {"ext v31.16b", "mul v31.4s, v31.4s, v30.4s"}},
    {ANVIL_ARCH_ARM64, 0, 64, {NULL, NULL}}, /* no 64-bit lane multiply */
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 32, {"vsldoi %v1, %v0, %v0, 4", "vmuluwm %v0, %v0, %v1"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 16, {"vmladduhm %v0, %v0, %v1, %v1", "vsubuhm %v0, %v0, %v1"}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, 32, {"vsldoi %v1, %v0, %v0, 4", "vmuluwm %v0, %v0, %v1"}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, 16, {"vmladduhm %v0, %v0, %v1, %v1", "vsubuhm %v0, %v0, %v1"}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, 8, {NULL, NULL}},  /* no byte multiply */
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, 16, {NULL, NULL}}, /* a lane multiply, no direct move out */
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8, 32, {NULL, NULL}}, /* the reductions are 64-bit mode only */
    {ANVIL_ARCH_PPC64, 0, 32, {NULL, NULL}},
    {ANVIL_ARCH_PPC32, 0, 32, {NULL, NULL}},
    {ANVIL_ARCH_ZARCH, 0, 32, {NULL, NULL}},
};

/* A trip too short for one vector iteration skips the vector setup: the
 * preheader ends in a branch to vec.setup, which holds the broadcasts (none
 * stay in the preheader), or to vec.join, whose PHIs resume the scalar loop
 * from the start or from the vector loop (from a masked tail's mask.join,
 * or from the preheader alone where mask.join leaves the loop).  With a
 * nonempty trip as the only
 * condition (no stores to overlap), the end selects the start for an empty
 * trip and the guard is start != end alone. */
static bool setup_guarded(const anvil_block_t *preheader)
{
    const anvil_instr_t *guard = preheader->last;
    if (!guard || guard->op != ANVIL_OP_BR_COND || !guard->true_block || !guard->false_block || !guard->true_block->name ||
        !guard->false_block->name || strncmp(guard->true_block->name, "vec.setup", 9) != 0 || strncmp(guard->false_block->name, "vec.join", 8) != 0)
        return false;
    for (const anvil_instr_t *instr = preheader->first; instr; instr = instr->next)
        if (instr->op == ANVIL_OP_SPLAT)
            return false;
    size_t splats = 0;
    for (const anvil_instr_t *instr = guard->true_block->first; instr; instr = instr->next)
        splats += instr->op == ANVIL_OP_SPLAT;
    /* vec.join resumes from the preheader's values (the start, the
     * accumulators' constant starting values) or vec.exit's. */
    size_t joined = 0;
    for (const anvil_instr_t *phi = guard->false_block->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
        if (phi->num_phi_incoming != 2 && phi->num_phi_incoming != 1)
            return false;
        for (size_t item = 0; item < phi->num_phi_incoming; item++) {
            const anvil_block_t *from = phi->phi_blocks[item];
            bool resumed = from->name && (strncmp(from->name, "vec.exit", 8) == 0 || strncmp(from->name, "mask.join", 9) == 0);
            if (from == preheader ? phi->operands[item]->kind != ANVIL_VAL_CONST_INT : !resumed)
                return false;
        }
        joined++;
    }
    const anvil_instr_t *test = guard->operands[0]->kind == ANVIL_VAL_INSTR ? guard->operands[0]->data.instr : NULL;
    const anvil_value_t *end = test && test->op == ANVIL_OP_CMP_NE ? test->operands[1] : NULL;
    bool selected = end && end->kind == ANVIL_VAL_INSTR && end->data.instr->op == ANVIL_OP_SELECT && end->data.instr->parent == preheader;
    for (const anvil_instr_t *instr = preheader->first; instr; instr = instr->next)
        selected &= instr->op != ANVIL_OP_AND || anvil_type_bit_width(instr->result->type) != 1;
    return splats > 0 && joined == 2 && selected;
}

static bool run_product_case(const product_case_t *test, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "product");
    anvil_type_t *element = test->bits == 8 ? anvil_type_u8(ctx) : test->bits == 16 ? anvil_type_u16(ctx) : test->bits == 32 ? anvil_type_u32(ctx)
                                                                                                                              : anvil_type_u64(ctx);
    anvil_type_t *index_type = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), index_type};
    anvil_func_t *func = anvil_func_create(module, "product", anvil_type_func(ctx, element, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, index_type, "i"), *product = anvil_build_phi(ctx, element, "p");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *factor = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "at"), "factor");
    anvil_value_t *next_product = anvil_build_mul(ctx, product, factor, "next_p");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_set_no_wrap(next, true);
    anvil_build_br(ctx, header);
    anvil_value_t *one = test->bits == 8 ? anvil_const_u8(ctx, 1) : test->bits == 16 ? anvil_const_u16(ctx, 1) : test->bits == 32 ? anvil_const_u32(ctx, 1)
                                                                                                                                 : anvil_const_u64(ctx, 1);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(product, one, func->entry);
    anvil_phi_add_incoming(product, next_product, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, product);

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);

    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    char *assembly = NULL;
    if (*completed) {
        size_t reductions = 0;
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
                reductions += instr->op == ANVIL_OP_REDUCE_MUL;
        bool vector = test->reduction[0] != NULL;
        valid &= (reductions > 0) == vector && (!vector || setup_guarded(func->entry));
        if (!valid)
            anvil_dump_module(stderr, module);
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                 (!vector || (strstr(assembly, test->reduction[0]) && strstr(assembly, test->reduction[1])));
    }
    if (!valid)
        fprintf(stderr, "product vectorize failure: arch=%d bits=%u allowance=%zu status=%d error=%s\n%s\n", (int)test->arch, test->bits, allowance,
                status, error, assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Source locations (doc/OPTIMIZATION.md, "Source Locations"): a loop with
 * a line per block, s += a[i] + k and b[i] = a[i] + k over i32 (one width:
 * broadcasts and identities in vec.setup, a reduction after the loop) or
 * b[i] = sext(i8 a[i]) + k (mixed widths), keeps a location on every
 * instruction but the PHIs once vectorized; the guard, vec.setup's and
 * vec.join's branches take the preheader branch's line, vec.header's test
 * the scalar header's. */
enum { LOCATED_ENTRY_LINE = 3, LOCATED_HEADER_LINE, LOCATED_BODY_LINE, LOCATED_EXIT_LINE };

static bool run_located_case(const target_case_t *target, bool mixed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "located");
    unsigned file = anvil_module_add_debug_file(module, "loop.c", NULL);
    anvil_type_t *i32 = anvil_type_i32(ctx), *element = mixed ? anvil_type_i8(ctx) : i32;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), anvil_type_ptr(ctx, i32), i32, i32};
    anvil_func_t *func = anvil_func_create(module, "located", anvil_type_func(ctx, i32, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_set_debug_loc(ctx, file, LOCATED_ENTRY_LINE, 1);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_set_debug_loc(ctx, file, LOCATED_HEADER_LINE, 1);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *sum = mixed ? NULL : anvil_build_phi(ctx, i32, "s");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_set_debug_loc(ctx, file, LOCATED_BODY_LINE, 1);
    anvil_value_t *value = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "at"), "value");
    if (mixed)
        value = anvil_build_sext(ctx, value, i32, "wide");
    anvil_value_t *shifted = anvil_build_add(ctx, value, anvil_func_get_param(func, 3), "shifted");
    anvil_build_store(ctx, shifted, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 1), &index, 1, "out"));
    anvil_value_t *next_sum = mixed ? NULL : anvil_build_add(ctx, sum, shifted, "next_s");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_set_no_wrap(next, true);
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    if (!mixed) {
        anvil_phi_add_incoming(sum, anvil_const_i32(ctx, 0), func->entry);
        anvil_phi_add_incoming(sum, next_sum, body);
    }
    anvil_set_insert_point(ctx, exit);
    anvil_set_debug_loc(ctx, file, LOCATED_EXIT_LINE, 1);
    anvil_build_ret(ctx, mixed ? anvil_const_i32(ctx, 0) : sum);
    anvil_clear_debug_loc(ctx);

    bool valid = anvil_pass_loop_vectorize(func) == ANVIL_PASS_RUN_CHANGED && anvil_func_verify(func, NULL, 0);
    size_t unlocated = 0, setup = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        bool entered = block->name && (strncmp(block->name, "vec.setup", 9) == 0 || strncmp(block->name, "vec.join", 8) == 0);
        setup += block->name && strncmp(block->name, "vec.setup", 9) == 0;
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            unlocated += instr->op != ANVIL_OP_PHI && !anvil_debug_loc_known(instr->loc);
            if (entered && instr == block->last && instr->loc.line != LOCATED_ENTRY_LINE)
                valid = false;
            if (block->name && strncmp(block->name, "vec.header", 10) == 0 && instr == block->last && instr->loc.line != LOCATED_HEADER_LINE)
                valid = false;
        }
    }
    const anvil_instr_t *guard = func->entry->last;
    valid = valid && setup == 1 && unlocated == 0 && guard && guard->op == ANVIL_OP_BR_COND && guard->loc.line == LOCATED_ENTRY_LINE;
    if (!valid) {
        fprintf(stderr, "loop vectorize locations failure: arch=%d mixed=%d: %zu instructions without a location\n", (int)target->arch, (int)mixed,
                unlocated);
        anvil_dump_module(stderr, module);
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* The remainder a vector loop leaves (fewer iterations than one vector
 * step) runs where it costs least for the CPU: a masked vector iteration
 * where the CPU has masked loads and stores of the lanes and they are
 * cheap, a vector epilogue at a narrower width, or the scalar loop.  The
 * loop is c[i] = a[i] + b[i] or s += a[i] (sum), over a count from a
 * parameter (trips 0) or a constant. */
enum {
    REMAINDER_WIDEN = 1,        /* the sum in 32 bits of zero-extended lanes */
    REMAINDER_INDEX = 2,        /* the index is returned after the loop */
    REMAINDER_EXIT_PHI = 4,     /* the exit reads the sum through a PHI */
};

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    unsigned bits;
    bool floating, sum;
    unsigned trips, flags;
    size_t vector_loops;        /* the vector loop, and a narrower epilogue */
    bool masked;                /* the remainder is a masked iteration */
    const char *expected;       /* in the assembly (NULL: no check) */
    const char *absent;         /* not in the assembly (NULL: no check) */
} remainder_case_t;

static const remainder_case_t remainder_cases[] = {
    /* Haswell: a loop of two loads and a store leaves at most 7 elements,
     * which a 128-bit epilogue runs for less than one or two masked
     * iterations of three masked accesses; a sum's masked loads pay. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, true, false, 0, 0, 2, false, "vaddps (%rdi,%r9,4), %xmm", "vmaskmov"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, false, true, 0, 0, 1, true, "vmaskmovps (", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 32, true, false, 0, 0, 2, false, "vaddps (%esi,%ecx,4), %xmm", "vmaskmov"},
    /* Zen 3: a masked store is microcoded (a 128-bit epilogue instead);
     * the masked load stays cheap. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN3, 32, false, false, 0, 0, 2, false, "vpaddd (%rdi,%r9,4), %xmm", "vmaskmov"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN3, 32, false, true, 0, 0, 1, true, "vmaskmovps (", NULL},
    /* AVX without AVX2: the store's mask would come from two 128-bit
     * compares (a 128-bit epilogue instead); the integer sum runs at 128
     * bits, where at most three scalar iterations cost less. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SANDYBRIDGE, 32, true, false, 0, 0, 2, false, "vaddps (%rdi,%r9,4), %xmm", "vmaskmov"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SANDYBRIDGE, 32, false, true, 0, 0, 1, false, "vpaddd %xmm", "vmaskmov"},
    /* No AVX: no masked access; no masked form of 8-bit lanes (a 128-bit
     * epilogue after the 256-bit loop). */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, 32, true, false, 0, 0, 1, false, NULL, "vmaskmov"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 32, false, true, 0, 0, 1, false, NULL, "vmaskmov"},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 8, false, false, 0, 0, 2, false, "%ymm", "vmaskmov"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 8, false, false, 0, 0, 1, true, "stxvl", NULL},
    /* Four float lanes: at most three scalar iterations cost less than a
     * masked one. */
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, 32, true, false, 0, 0, 1, false, NULL, "lxvl"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, 32, true, false, 0, 0, 1, false, NULL, "lxvl"},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V1, 16, false, false, 0, 0, 1, true, "whilelo p0.h", NULL},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_N1, 16, false, false, 0, 0, 1, false, NULL, "whilelo"},
    /* The count form with a reduction: the lane mask keeps the sum's lanes. */
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V1, 8, false, true, 0, 0, 1, true, "whilelo p0.b", NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 16, false, true, 0, 0, 1, true, "lxvl", NULL},
    /* A widening sum: the lanes past the count accumulate zero. */
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER9, 8, false, true, 0, REMAINDER_WIDEN, 1, true, "lxvl", NULL},
    {ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_NEOVERSE_V1, 16, false, true, 0, REMAINDER_WIDEN, 1, true, "ld1h", NULL},
    /* The index read after the loop, through the exit's merge; an exit
     * PHI, where the tail goes back through the scalar loop's test. */
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, 8, false, false, 0, REMAINDER_INDEX, 1, true, "stxvl", NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, false, true, 0, REMAINDER_EXIT_PHI, 1, true, "vmaskmovps (", NULL},
    /* A constant count: 29 iterations, 3 vectors of 8 and 5 left. */
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, true, false, 29, 0, 1, true, "vmaskmovps %ymm", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 32, true, false, 29, 0, 1, true, "vmaskmovps %ymm", NULL},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 32, true, false, 29, REMAINDER_INDEX, 1, true, "vmaskmovps %ymm", NULL},
};

static bool run_remainder_case(const remainder_case_t *test, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "remainder");
    anvil_type_t *element = test->floating ? anvil_type_f32(ctx) : integer_type(ctx, test->bits, false), *i32 = anvil_type_i32(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, element);
    anvil_type_t *params[] = {pointer, pointer, pointer, i32};
    bool widen = test->flags & REMAINDER_WIDEN;
    anvil_type_t *total_type = widen ? anvil_type_u32(ctx) : element;
    anvil_type_t *result = test->sum ? total_type : test->flags & REMAINDER_INDEX ? i32 : anvil_type_void(ctx);
    anvil_func_t *func = anvil_func_create(module, "remainder", anvil_type_func(ctx, result, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *total = test->sum ? anvil_build_phi(ctx, total_type, "total") : NULL;
    anvil_value_t *limit = test->trips ? anvil_const_i32(ctx, (int32_t)test->trips) : anvil_func_get_param(func, 3);
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, limit, "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *a = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "a.address"), "a");
    anvil_value_t *value;
    if (test->sum) {
        anvil_value_t *lane = widen ? anvil_build_zext(ctx, a, total_type, "widened") : a;
        value = test->floating ? anvil_build_fadd(ctx, total, lane, "sum") : anvil_build_add(ctx, total, lane, "sum");
    } else {
        anvil_value_t *b = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 1), &index, 1, "b.address"), "b");
        value = test->floating ? anvil_build_fadd(ctx, a, b, "sum") : anvil_build_add(ctx, a, b, "sum");
        anvil_build_store(ctx, value, anvil_build_gep(ctx, element, anvil_func_get_param(func, 2), &index, 1, "c.address"));
    }
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    if (total) {
        anvil_phi_add_incoming(total, anvil_const_zero(ctx, total_type), func->entry);
        anvil_phi_add_incoming(total, value, body);
    }
    anvil_set_insert_point(ctx, exit);
    if (total && (test->flags & REMAINDER_EXIT_PHI)) {
        anvil_value_t *merged = anvil_build_phi(ctx, total_type, "total.out");
        anvil_phi_add_incoming(merged, total, header);
        anvil_build_ret(ctx, merged);
    } else if (total) {
        anvil_build_ret(ctx, total);
    } else if (test->flags & REMAINDER_INDEX) {
        anvil_build_ret(ctx, index);
    } else {
        anvil_build_ret_void(ctx);
    }

    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool valid = anvil_func_verify(func, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    size_t vector_loops = 0, masked = 0, merged = 0, overlap_checks = 0;
    char *assembly = NULL;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        valid &= block->remainder_checked == NULL;
    if (*completed) {
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            vector_loops += strncmp(block->name, "vec.body", 8) == 0;
            for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
                masked += instr->op == ANVIL_OP_MASKED_LOAD || instr->op == ANVIL_OP_MASKED_STORE;
                merged += instr->op == ANVIL_OP_PHI && instr->result->name && strcmp(instr->result->name, "vec.done") == 0;
                overlap_checks += instr->op == ANVIL_OP_CMP_UGE;
            }
        }
        /* The stored stream against each loaded one, once: an epilogue
         * takes the vector loop's verdict. */
        valid &= overlap_checks == (test->sum ? 0u : 2u);
        valid &= status == ANVIL_PASS_RUN_CHANGED && vector_loops == test->vector_loops && (masked != 0) == test->masked;
        /* After a masked tail, the exit merges the index or the sum read
         * after the loop; an exit PHI keeps the way back through the scalar
         * loop. */
        bool read_after = (test->flags & REMAINDER_INDEX) || (test->sum && !(test->flags & REMAINDER_EXIT_PHI));
        valid &= (merged != 0) == (test->masked && read_after);
        valid &= anvil_pass_loop_vectorize(func) == ANVIL_PASS_RUN_UNCHANGED;
        size_t length = 0;
        valid &= anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        valid &= !test->expected || (assembly && strstr(assembly, test->expected));
        valid &= !test->absent || (assembly && !strstr(assembly, test->absent));
    }
    if (!valid) {
        fprintf(stderr, "remainder failure: arch=%d cpu=%d bits=%u sum=%d trips=%u allowance=%zu status=%d loops=%zu masked=%zu error=%s\n%s\n",
                (int)test->arch, (int)test->cpu, test->bits, test->sum, test->trips, allowance, status, vector_loops, masked, error,
                assembly ? assembly : "");
        anvil_dump_module(stderr, module);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* sum_<k>(a, n): s += a[i] over i32 lanes, which on Haswell takes a
 * masked tail whose mask compares the lane numbers with the count. */
static anvil_func_t *build_masked_sum(anvil_module_t *module, const char *name)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, i32), i32};
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *total = anvil_build_phi(ctx, i32, "total");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *a = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(func, 0), &index, 1, "a.address"), "a");
    anvil_value_t *sum = anvil_build_add(ctx, total, a, "sum");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(total, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(total, sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, total);
    return func;
}

/* The module's lane tables ("lanes." globals), and whether each is read. */
static size_t lane_tables(const anvil_module_t *module, bool *all_read)
{
    size_t tables = 0;
    *all_read = true;
    for (const anvil_global_t *global = module->globals; global; global = global->next) {
        if (!global->value->name || strncmp(global->value->name, "lanes.", 6) != 0)
            continue;
        tables++;
        bool read = false;
        for (const anvil_func_t *func = module->funcs; func && !read; func = func->next)
            for (const anvil_block_t *block = func->blocks; block && !read; block = block->next)
                for (const anvil_instr_t *instr = block->first; instr && !read; instr = instr->next)
                    for (size_t o = 0; o < instr->num_operands; o++)
                        read |= instr->operands[o] == global->value;
        *all_read &= read;
    }
    return tables;
}

/* Two loops of one module whose masked tails need the lane numbers of one
 * type share one table; with allocation failing anywhere, no table is
 * left unread. */
static bool run_shared_lane_table_case(void)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 2000 && !completed; allowance++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
        anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_64_HASWELL);
        anvil_module_t *module = anvil_module_create(ctx, "tables");
        anvil_func_t *first = build_masked_sum(module, "sum_a"), *second = build_masked_sum(module, "sum_b");
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t one = anvil_pass_loop_vectorize(first);
        anvil_pass_result_t two = one == ANVIL_PASS_RUN_ERROR ? ANVIL_PASS_RUN_ERROR : anvil_pass_loop_vectorize(second);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        bool all_read = false;
        size_t tables = lane_tables(module, &all_read);
        completed = one == ANVIL_PASS_RUN_CHANGED && two == ANVIL_PASS_RUN_CHANGED;
        char error[256] = {0};
        bool valid = anvil_module_verify(module, error, sizeof(error)) && all_read && tables <= 1 && (!completed || tables == 1);
        if (!valid)
            fprintf(stderr, "shared lane table: allowance %zu, results %d %d, %zu tables, all read %d: %s\n", allowance, (int)one, (int)two, tables,
                    (int)all_read, error);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
        if (!valid)
            return false;
    }
    return completed;
}

int main(void)
{
    if (!run_shared_lane_table_case())
        return 1;
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        if (!run_located_case(&targets[target], false) || !run_located_case(&targets[target], true))
            return 1;
    }
    /* PPC32 vectorizes no reductions (64-bit mode only): the mixed case. */
    static const target_case_t ppc32 = {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8, {{NULL}}};
    if (!run_located_case(&ppc32, true))
        return 1;
    for (size_t test = 0; test < sizeof(product_cases) / sizeof(product_cases[0]); test++) {
        bool completed = false;
        if (!run_product_case(&product_cases[test], SIZE_MAX, &completed) || !completed)
            return 1;
    }
    {
        /* Allocation failure at every point of the ARM64 word product. */
        const product_case_t swept = {ANVIL_ARCH_ARM64, 0, 32, {"ext v31.16b", "mul v31.4s, v31.4s, v30.4s"}};
        bool completed = false;
        for (size_t allowance = 0; allowance < 800 && !completed; allowance++) {
            if (!run_product_case(&swept, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        for (step_shape_t shape = STEP_SIGNED_BELOW; shape < STEP_SHAPES; shape++) {
            if (!run_index_step_case(&targets[target], shape))
                return 1;
        }
    }
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        for (resume_mode_t mode = RESUMED; mode < RESUME_MODES; mode++) {
            if (!run_resumed_case(&targets[target], mode))
                return 1;
        }
    }
    if (!run_scalar_count_case())
        return 1;
    for (size_t test = 0; test < sizeof(remainder_cases) / sizeof(remainder_cases[0]); test++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 1000 && !completed; allowance++) {
            if (!run_remainder_case(&remainder_cases[test], allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        if (!run_fp_compare_case(&targets[target], false) || !run_fp_compare_case(&targets[target], true))
            return 1;
    }
    /* Unpriced on single values, dear on lanes: the SWAR sum (12) the
     * scalar count lowers by costs more than the lanes' count; priced at 1
     * on single values, the loop stays scalar. */
    if (!run_count_price_case(0, 20, true) || !run_count_price_case(1, 20, false))
        return 1;
    for (size_t test = 0; test < sizeof(saturate_cases) / sizeof(saturate_cases[0]); test++) {
        if (!run_saturate_case(&saturate_cases[test]))
            return 1;
    }
    for (size_t test = 0; test < sizeof(abs_cases) / sizeof(abs_cases[0]); test++) {
        if (!run_abs_case(&abs_cases[test]))
            return 1;
    }
    for (size_t test = 0; test < sizeof(accumulate_cases) / sizeof(accumulate_cases[0]); test++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 400 && !completed; allowance++) {
            if (!run_accumulate_case(&accumulate_cases[test], test == 0 ? allowance : SIZE_MAX, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    if (!run_contract_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 0, true, "vfmadd213sd %xmm2, %xmm1, %xmm0") ||
        !run_contract_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 0, true, "vfmadd2") ||
        !run_contract_case(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, 0, true, NULL) || !run_contract_case(ANVIL_ARCH_X86_64, 0, 0, true, NULL) ||
        !run_contract_case(ANVIL_ARCH_ARM64, 0, 0, true, "fmadd d") || !run_contract_case(ANVIL_ARCH_ARM64, 0, 0, false, NULL) ||
        !run_contract_case(ANVIL_ARCH_PPC64, 0, 0, true, "fmadd %f"))
        return 1;
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 500 && !completed; allowance++) {
            if (!run_count_case(target, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 500 && !completed; allowance++) {
            if (!run_search_case(target, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 800 && !completed; allowance++) {
            if (!run_open_search_case(target, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    for (size_t target = 0; target < sizeof(targets) / sizeof(targets[0]); target++) {
        bool completed = false;
        for (size_t allowance = 0; allowance < 800 && !completed; allowance++) {
            if (!run_case(&targets[target], VECTORIZED, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
        for (unsigned mode = VECTORIZED; mode < MODE_COUNT; mode++) {
            if (!run_case(&targets[target], mode, SIZE_MAX, &completed) || !completed)
                return 1;
        }
    }
    /* CPUs without the form: AMD K10 has no SSE4.1 (the SSE2 widening, no
     * pmovsxdq); a Haswell without FMA3 has no fused multiply-add. */
    static const accumulate_case_t k10 = {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_K10, true, 32, 64, "punpckhdq"};
    bool k10_completed = false;
    if (!run_accumulate_case(&k10, SIZE_MAX, &k10_completed) || !k10_completed ||
        !run_contract_case(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_FEATURE_X86_FMA, true, NULL))
        return 1;
    /* Without vectors: 32-bit PowerPC's default CPU, the SystemZ family. */
    static const target_case_t plain[] = {{ANVIL_ARCH_PPC32, 0, {{NULL}}}, {ANVIL_ARCH_ZARCH, 0, {{NULL}}}, {ANVIL_ARCH_S390, 0, {{NULL}}},
                                          {ANVIL_ARCH_S370_XA, 0, {{NULL}}}, {ANVIL_ARCH_S370, 0, {{NULL}}}};
    size_t vector_targets = sizeof(targets) / sizeof(targets[0]);
    for (size_t target = 0; target < vector_targets + sizeof(plain) / sizeof(plain[0]); target++) {
        const target_case_t *tested = target < vector_targets ? &targets[target] : &plain[target - vector_targets];
        for (int shape = 0; shape < ADJACENT_SHAPES; shape++) {
            bool completed = false;
            for (size_t allowance = 0; allowance < 200 && !completed; allowance++) {
                if (!run_adjacent_case(tested, target < vector_targets, (adjacent_shape_t)shape, allowance, &completed))
                    return 1;
            }
            if (!completed)
                return 1;
        }
    }
    for (size_t target = 0; target < vector_targets + sizeof(plain) / sizeof(plain[0]); target++) {
        anvil_arch_t arch = target < vector_targets ? targets[target].arch : plain[target - vector_targets].arch;
        bool completed = false;
        for (size_t allowance = 0; allowance < 100 && !completed; allowance++) {
            if (!run_memory_loop_case(arch, allowance, &completed))
                return 1;
        }
        if (!completed)
            return 1;
    }
    puts("loop vectorize regression: PASS");
    return 0;
}
