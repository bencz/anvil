/* Lane conversions, sign operations and integer minimum/maximum on
 * vectors (anvil_build_widen, anvil_build_narrow, the casts between
 * vectors, FNEG/FABS, anvil_build_min_max): the verifier's type rules, the
 * instruction each SIMD target prints for them, scalar minimum/maximum
 * where a target prices it, the loop vectorizer's mixed widths, SLP's
 * conversions and negations, the minimum formed from a select, and
 * allocation failure while building, vectorizing and printing. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu; /* 0: the architecture's default */
    /* Printed for: signed bytes widened (low, high), words narrowed,
     * i32 to f32, f32 widened to f64, f64 narrowed to f32, fneg, smin;
     * fabs of f64, umin of bytes, i64 truncated to i32, i32 sign-extended
     * to i64 (build_more). */
    const char *expected[12];
    /* Printed for the vectorized loops (lv_mode_t) and SLP trees
     * (slp_mode_t). */
    const char *loops[4];
    const char *trees[2];
} target_case_t;

static const target_case_t targets[] = {
    {ANVIL_ARCH_X86_64, 0,
     {"punpcklbw", "punpckhbw", "packssdw", "cvtdq2ps", "cvtps2pd", "movlhps", "xorps", "pminsw", "andpd", "pminub", "shufps $0x88", "punpckldq"},
     {"punpcklbw", "packssdw", "cvttpd2dq", "pcmpgtd"}, {"cvtdq2ps", "xorps"}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM,
     {"pmovsxbw", "punpckhbw", "packssdw", "cvtdq2ps", "cvtps2pd", "movlhps", "xorps", "pminsw", "andpd", "pminub", "shufps $0x88", "pmovsxdq"},
     {"pmovsxbw", "packssdw", "cvttpd2dq", "pminsd"}, {"cvtdq2ps", "xorps"}},
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL,
     {"vpmovsxbw", "vpshufd $0xee", "vpackssdw", "vcvtdq2ps", "vcvtps2pd", "vmovlhps", "vxorps", "vpminsw", "vandpd", "vpminub", "vshufps $0x88", "vpmovsxdq"},
     {"vpmovsxbw", "vpackssdw", "vcvttpd2dq", "vpminsd %ymm"}, {"vcvtdq2ps", "vxorps"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL,
     {"vpmovsxbw", "vpshufd $0xee", "vpackssdw", "vcvtdq2ps", "vcvtps2pd", "vmovlhps", "vxorps", "vpminsw", "vandpd", "vpminub", "vshufps $0x88", "vpmovsxdq"},
     {"vpmovsxbw", "vpackssdw", "vcvttpd2dq", "vpminsd %ymm"}, {"vcvtdq2ps", "vxorps"}},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4,
     {"punpcklbw", "punpckhbw", "packssdw", "cvtdq2ps", "cvtps2pd", "movlhps", "xorps", "pminsw", "andpd", "pminub", "shufps $0x88", "punpckldq"},
     {"punpcklbw", "packssdw", "cvttpd2dq", "pcmpgtd"}, {"cvtdq2ps", "xorps"}},
    {ANVIL_ARCH_ARM64, 0, {"sxtl v", "sxtl2 v", "uzp1 v", "scvtf v", "fcvtl v", "fcvtn2 v", "fneg v", "smin v", "fabs v16.2d", "umin v17.16b", "uzp1 v18.4s", "sxtl v19.2d"},
     {"sxtl2 v", "uzp1 v", "fcvtzs v", "smin v"}, {"scvtf v", "fneg v"}},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8,
     {"vupkhsb", "vupklsb", "vpkuwum", "xvcvsxwsp", "xvcvspdp", "vmrgew", "xvnegsp", "vminsh", "xvabsdp", "vminub", "vpkudum", "vupkhsw"},
     {"vupklsb", "vpkuwum", "vpkudum", "vminsw"}, {"xvcvsxwsp", "xvnegsp"}},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8,
     {"vupkhsb", "xxpermdi", "vpkuwum", "xvcvsxwsp", "xvcvspdp", "vmrgew", "xvnegsp", "vminsh", "xvabsdp", "vminub", "vpkudum", "vupkhsw"},
     {"vupklsb", "vpkuwum", "vpkudum", "vminsw"}, {"xvcvsxwsp", "xvnegsp"}},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8,
     {"vupkhsb", "vupklsb", "vpkuwum", "xvcvsxwsp", "xvcvspdp", "vmrgew", "xvnegsp", "vminsh", "xvabsdp", "vminub", "vpkudum", "vupkhsw"},
     {"vupklsb", "vpkuwum", "vpkudum", "vminsw"}, {"xvcvsxwsp", "xvnegsp"}},
};

/* Loops: out[i] = sext(i8 in[i]) to i32; trunc(i32 in[i]) to i16;
 * fptosi(f64 in[i]) to i32 (mixed widths, anvil_pass_loop_vectorize);
 * in[i] < in2[i] ? in[i] : in2[i] on i32 (the O2 pipeline, a minimum where
 * the target prices it). */
typedef enum { LV_WIDEN, LV_NARROW, LV_CONVERT, LV_MINIMUM, LV_MODES } lv_mode_t;

/* Trees: four stores of sitofp(i32 in[k]) or of fneg(f32 in[k]). */
typedef enum { SLP_CONVERT, SLP_NEGATE, SLP_MODES } slp_mode_t;

/* void f(void *in, void *out): out = op(in vectors). */
static anvil_func_t *begin(anvil_module_t *module, const char *name, anvil_value_t **in, anvil_value_t **out)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_type_t *params[] = {pointer, pointer};
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    if (!func)
        return NULL;
    anvil_set_insert_point(ctx, func->entry);
    *in = anvil_func_get_param(func, 0);
    *out = anvil_func_get_param(func, 1);
    return func;
}

static anvil_value_t *load_vector(anvil_ctx_t *ctx, anvil_type_t *vector, anvil_value_t *base, int64_t index)
{
    anvil_value_t *offset = anvil_const_i64(ctx, index);
    anvil_value_t *address = anvil_build_gep(ctx, vector, anvil_build_bitcast(ctx, base, anvil_type_ptr(ctx, vector), "base"), &offset, 1, "at");
    return anvil_build_load(ctx, vector, address, "lanes");
}

static bool put_vector(anvil_ctx_t *ctx, anvil_value_t *value, anvil_value_t *base, int64_t index)
{
    anvil_value_t *offset = anvil_const_i64(ctx, index);
    anvil_type_t *vector = anvil_value_get_type(value);
    anvil_value_t *address = anvil_build_gep(ctx, vector, anvil_build_bitcast(ctx, base, anvil_type_ptr(ctx, vector), "base"), &offset, 1, "at");
    return value && anvil_build_store(ctx, value, address);
}

static bool store_vector(anvil_ctx_t *ctx, anvil_value_t *value, anvil_value_t *base, int64_t index)
{
    return put_vector(ctx, value, base, index) && anvil_build_ret_void(ctx);
}

static bool build_widen(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_value_t *in, *out;
    if (!begin(module, "widen_bytes", &in, &out))
        return false;
    anvil_type_t *bytes = anvil_type_vector(ctx, anvil_type_i8(ctx), 16), *words = anvil_type_vector(ctx, anvil_type_i16(ctx), 8);
    anvil_value_t *x = load_vector(ctx, bytes, in, 0);
    anvil_value_t *low = anvil_build_widen(ctx, ANVIL_OP_SEXT, x, false, words, "low");
    anvil_value_t *high = anvil_build_widen(ctx, ANVIL_OP_SEXT, x, true, words, "high");
    anvil_value_t *offset = anvil_const_i64(ctx, 1);
    anvil_value_t *second = anvil_build_gep(ctx, words, anvil_build_bitcast(ctx, out, anvil_type_ptr(ctx, words), "base"), &offset, 1, "at");
    return low && high && anvil_build_store(ctx, high, second) && store_vector(ctx, low, out, 0);
}

static bool build_narrow(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_value_t *in, *out;
    if (!begin(module, "narrow_words", &in, &out))
        return false;
    anvil_type_t *dwords = anvil_type_vector(ctx, anvil_type_i32(ctx), 4), *words = anvil_type_vector(ctx, anvil_type_i16(ctx), 8);
    anvil_value_t *low = load_vector(ctx, dwords, in, 0), *high = load_vector(ctx, dwords, in, 1);
    return store_vector(ctx, anvil_build_narrow(ctx, ANVIL_OP_TRUNC, low, high, words, "joined"), out, 0);
}

static bool build_same_width(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_value_t *in, *out;
    if (!begin(module, "convert_words", &in, &out))
        return false;
    anvil_type_t *dwords = anvil_type_vector(ctx, anvil_type_i32(ctx), 4), *singles = anvil_type_vector(ctx, anvil_type_f32(ctx), 4);
    return store_vector(ctx, anvil_build_sitofp(ctx, load_vector(ctx, dwords, in, 0), singles, "converted"), out, 0);
}

static bool build_fp_widths(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_value_t *in, *out;
    if (!begin(module, "fp_widths", &in, &out))
        return false;
    anvil_type_t *singles = anvil_type_vector(ctx, anvil_type_f32(ctx), 4), *doubles = anvil_type_vector(ctx, anvil_type_f64(ctx), 2);
    anvil_value_t *x = load_vector(ctx, singles, in, 0);
    anvil_value_t *low = anvil_build_widen(ctx, ANVIL_OP_FPEXT, x, false, doubles, "low");
    anvil_value_t *high = anvil_build_widen(ctx, ANVIL_OP_FPEXT, x, true, doubles, "high");
    anvil_value_t *sum = anvil_build_fadd(ctx, low, high, "sum");
    return store_vector(ctx, anvil_build_narrow(ctx, ANVIL_OP_FPTRUNC, sum, low, singles, "back"), out, 0);
}

static bool build_sign_min(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_value_t *in, *out;
    if (!begin(module, "sign_min", &in, &out))
        return false;
    anvil_type_t *singles = anvil_type_vector(ctx, anvil_type_f32(ctx), 4), *words = anvil_type_vector(ctx, anvil_type_i16(ctx), 8);
    anvil_value_t *x = load_vector(ctx, singles, in, 0);
    anvil_value_t *negated = anvil_build_fneg(ctx, anvil_build_fabs(ctx, x, "magnitude"), "negated");
    anvil_value_t *a = load_vector(ctx, words, in, 1), *b = load_vector(ctx, words, in, 2);
    anvil_value_t *least = anvil_build_min_max(ctx, ANVIL_OP_SMIN, a, b, "least");
    anvil_value_t *offset = anvil_const_i64(ctx, 1);
    anvil_value_t *second = anvil_build_gep(ctx, words, anvil_build_bitcast(ctx, out, anvil_type_ptr(ctx, words), "base"), &offset, 1, "at");
    return least && anvil_build_store(ctx, least, second) && store_vector(ctx, negated, out, 0);
}

/* fabs of doubles, the unsigned minimum of bytes, doublewords truncated to
 * words and words sign-extended to doublewords. */
static bool build_more(anvil_module_t *module)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_value_t *in, *out;
    if (!begin(module, "more_lanes", &in, &out))
        return false;
    anvil_type_t *doubles = anvil_type_vector(ctx, anvil_type_f64(ctx), 2), *bytes = anvil_type_vector(ctx, anvil_type_u8(ctx), 16);
    anvil_type_t *quads = anvil_type_vector(ctx, anvil_type_i64(ctx), 2), *dwords = anvil_type_vector(ctx, anvil_type_i32(ctx), 4);
    anvil_value_t *magnitude = anvil_build_fabs(ctx, load_vector(ctx, doubles, in, 0), "magnitude");
    anvil_value_t *least = anvil_build_min_max(ctx, ANVIL_OP_UMIN, load_vector(ctx, bytes, in, 1), load_vector(ctx, bytes, in, 2), "least");
    anvil_value_t *words = anvil_build_narrow(ctx, ANVIL_OP_TRUNC, load_vector(ctx, quads, in, 3), load_vector(ctx, quads, in, 4), dwords, "words");
    anvil_value_t *wide = anvil_build_widen(ctx, ANVIL_OP_SEXT, load_vector(ctx, dwords, in, 5), false, quads, "wide");
    anvil_value_t *results[] = {magnitude, least, words, wide};
    for (int64_t at = 1; at < 4; at++) {
        if (!results[at] || !put_vector(ctx, results[at], out, at))
            return false;
    }
    return store_vector(ctx, magnitude, out, 0);
}

static bool build_module(anvil_module_t *module)
{
    return build_widen(module) && build_narrow(module) && build_same_width(module) && build_fp_widths(module) && build_sign_min(module) &&
           build_more(module);
}

static anvil_ctx_t *target_context(const target_case_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (ctx && target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    return ctx;
}

static bool check_target(const target_case_t *target)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "lane_ops") : NULL;
    char *text = NULL, *dump = NULL;
    size_t length = 0, dump_size = 0;
    char error[256] = {0};
    FILE *dump_file = ctx ? open_memstream(&dump, &dump_size) : NULL;
    if (dump_file)
        anvil_ctx_set_mir_dump(ctx, dump_file);
    bool ok = dump_file && module && build_module(module) && anvil_module_verify(module, error, sizeof(error)) &&
              anvil_module_codegen(module, &text, &length) == ANVIL_OK;
    if (dump_file)
        fclose(dump_file);
    for (size_t at = 0; ok && at < sizeof(target->expected) / sizeof(target->expected[0]); at++) {
        if (!has_line(text, "\t", target->expected[at])) {
            fprintf(stderr, "arch %d cpu %d: no %s in\n%s\n", (int)target->arch, (int)target->cpu, target->expected[at], text);
            ok = false;
        }
    }
    /* The MachineIR dump names a lane conversion's operation and shape. */
    const char *dumped[] = {"VECTOR sext widen_low", "VECTOR sext widen_high", "VECTOR trunc narrow"};
    for (size_t at = 0; ok && at < sizeof(dumped) / sizeof(dumped[0]); at++) {
        if (!strstr(dump, dumped[at])) {
            fprintf(stderr, "arch %d cpu %d: no %s in the MachineIR dump\n", (int)target->arch, (int)target->cpu, dumped[at]);
            ok = false;
        }
    }
    free(dump);
    if (!ok && !text)
        fprintf(stderr, "arch %d cpu %d: %s %s\n", (int)target->arch, (int)target->cpu, error, ctx ? anvil_ctx_get_error(ctx) : "");
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Shapes the verifier and the builders refuse. */
static bool check_types(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "lane_types");
    anvil_value_t *in, *out;
    bool ok = begin(module, "refused", &in, &out) != NULL;
    anvil_type_t *bytes = anvil_type_vector(ctx, anvil_type_i8(ctx), 16), *words = anvil_type_vector(ctx, anvil_type_i16(ctx), 8);
    anvil_type_t *dwords = anvil_type_vector(ctx, anvil_type_i32(ctx), 4), *singles = anvil_type_vector(ctx, anvil_type_f32(ctx), 4);
    anvil_value_t *x = load_vector(ctx, bytes, in, 0), *w = load_vector(ctx, dwords, in, 1);
    /* Four times as wide, an FP cast of integers, a narrowing that widens,
     * an unsigned minimum of a vector and a scalar, lane counts apart. */
    ok = ok && !anvil_build_widen(ctx, ANVIL_OP_SEXT, x, false, dwords, "ratio");
    ok = ok && !anvil_build_widen(ctx, ANVIL_OP_FPEXT, x, false, words, "kind");
    ok = ok && !anvil_build_narrow(ctx, ANVIL_OP_ZEXT, w, w, words, "widens");
    ok = ok && !anvil_build_min_max(ctx, ANVIL_OP_UMIN, w, anvil_const_i32(ctx, 1), "mixed");
    ok = ok && !anvil_build_sitofp(ctx, x, singles, "lanes");
    ok = ok && !anvil_build_min_max(ctx, ANVIL_OP_ADD, w, w, "operation");
    anvil_value_t *joined = anvil_build_narrow(ctx, ANVIL_OP_TRUNC, w, w, words, "joined");
    ok = ok && joined && store_vector(ctx, joined, out, 0);
    char error[256];
    ok = ok && anvil_module_verify(module, error, sizeof(error));
    /* A cast the instruction no longer accepts. */
    joined->data.instr->lane_cast = ANVIL_OP_FPTRUNC;
    ok = ok && !anvil_module_verify(module, error, sizeof(error));
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Scalar minimum: an instruction only where the CPU has one (ARM64 CSSC);
 * elsewhere the select of a comparison stays. */
static bool check_scalar(anvil_cpu_model_t cpu, const char *expected, const char *absent)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_ctx_set_cpu(ctx, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "scalar_min");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_func_t *func = anvil_func_create(module, "least", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
    anvil_value_t *less = anvil_build_cmp_lt(ctx, a, b, "less");
    bool ok = anvil_build_ret(ctx, anvil_build_select(ctx, less, a, b, "least"));
    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    ok = ok && anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR;
    char *text = NULL;
    size_t length = 0;
    ok = ok && anvil_module_codegen(module, &text, &length) == ANVIL_OK && has_line(text, "\t", expected) && !has_line(text, "\t", absent);
    if (!ok && text)
        fprintf(stderr, "scalar minimum, cpu %d: expected %s without %s in\n%s\n", (int)cpu, expected, absent, text);
    free(text);
    anvil_pass_manager_destroy(manager);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* A scalar minimum built through the API (anvil_build_min_max) for a CPU
 * that prices none: code generation fails with an error, never a crash.
 * This marks the gap that the legalization of unpriced operations (a
 * compare and a select, doc/REVIEW.md V10) closes, after which every
 * target must print it; ARM64 with CSSC prints `smin` already. */
static bool check_scalar_gap(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (cpu)
        anvil_ctx_set_cpu(ctx, cpu);
    anvil_module_t *module = anvil_module_create(ctx, "scalar_gap");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32, i32};
    anvil_func_t *func = anvil_func_create(module, "least", anvil_type_func(ctx, i32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *least = anvil_build_min_max(ctx, ANVIL_OP_SMIN, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "least");
    bool priced = anvil_vector_shape_cost(ctx, ANVIL_OP_SMIN, i32, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
    bool ok = least && anvil_build_ret(ctx, least);
    char *text = NULL;
    size_t length = 0;
    anvil_error_t status = ok ? anvil_module_codegen(module, &text, &length) : ANVIL_OK;
    ok = ok && (priced ? status == ANVIL_OK && has_line(text, "\t", "smin") : status != ANVIL_OK);
    if (!ok)
        fprintf(stderr, "scalar minimum gap, arch %d cpu %d: priced %d, status %d\n", (int)arch, (int)cpu, priced, (int)status);
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

static anvil_func_t *build_loop(anvil_module_t *module, lv_mode_t mode)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *from = mode == LV_WIDEN ? anvil_type_i8(ctx) : mode == LV_CONVERT ? anvil_type_f64(ctx) : i32;
    anvil_type_t *to = mode == LV_NARROW ? anvil_type_i16(ctx) : i32;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, from), anvil_type_ptr(ctx, from), anvil_type_ptr(ctx, to), i32};
    anvil_func_t *func = anvil_func_create(module, "lanes", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    if (!func)
        return NULL;
    anvil_func_set_fp_vectorization(func, true);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 3), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *value = anvil_build_load(ctx, from, anvil_build_gep(ctx, from, anvil_func_get_param(func, 0), &index, 1, "at"), "value");
    if (mode == LV_WIDEN) {
        value = anvil_build_sext(ctx, value, to, "wide");
    } else if (mode == LV_NARROW) {
        value = anvil_build_trunc(ctx, value, to, "narrow");
    } else if (mode == LV_CONVERT) {
        value = anvil_build_fptosi(ctx, value, to, "integer");
    } else {
        anvil_value_t *other = anvil_build_load(ctx, from, anvil_build_gep(ctx, from, anvil_func_get_param(func, 1), &index, 1, "at2"), "other");
        value = anvil_build_select(ctx, anvil_build_cmp_lt(ctx, value, other, "less"), value, other, "least");
    }
    anvil_build_store(ctx, value, anvil_build_gep(ctx, to, anvil_func_get_param(func, 2), &index, 1, "out"));
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    return anvil_build_ret_void(ctx) ? func : NULL;
}

static anvil_func_t *build_tree(anvil_module_t *module, slp_mode_t mode)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_type_t *f32 = anvil_type_f32(ctx), *from = mode == SLP_CONVERT ? anvil_type_i32(ctx) : f32;
    anvil_type_t *params[] = {anvil_type_ptr(ctx, from), anvil_type_ptr(ctx, f32)};
    anvil_func_t *func = anvil_func_create(module, "tree", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    if (!func)
        return NULL;
    anvil_func_set_fp_vectorization(func, true);
    anvil_set_insert_point(ctx, func->entry);
    /* Loads first: a store may overlap the input. */
    anvil_value_t *values[4];
    for (int64_t lane = 0; lane < 4; lane++) {
        anvil_value_t *at = anvil_const_i64(ctx, lane);
        values[lane] = anvil_build_load(ctx, from, anvil_build_gep(ctx, from, anvil_func_get_param(func, 0), &at, 1, "in"), "value");
    }
    for (int64_t lane = 0; lane < 4; lane++) {
        anvil_value_t *at = anvil_const_i64(ctx, lane), *value = values[lane];
        value = mode == SLP_CONVERT ? anvil_build_sitofp(ctx, value, f32, "converted") : anvil_build_fneg(ctx, value, "negated");
        anvil_build_store(ctx, value, anvil_build_gep(ctx, f32, anvil_func_get_param(func, 1), &at, 1, "out"));
    }
    return anvil_build_ret_void(ctx) ? func : NULL;
}

/* Builds loop or tree `mode` (trees from LV_MODES on) and runs its pass,
 * allocation failing after `allowance` successes (SIZE_MAX: never); the
 * module stays valid, and when the pass completed it vectorized and prints
 * the target's instruction. */
static bool run_vectorizer(const target_case_t *target, size_t mode, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = target_context(target);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "vectorized") : NULL;
    bool tree = mode >= LV_MODES;
    anvil_func_t *func = !module ? NULL : tree ? build_tree(module, (slp_mode_t)(mode - LV_MODES)) : build_loop(module, (lv_mode_t)mode);
    const char *expected = tree ? target->trees[mode - LV_MODES] : target->loops[mode];
    if (!func) {
        anvil_ctx_destroy(ctx);
        return false;
    }
    anvil_pass_manager_t *manager = mode == LV_MINIMUM ? anvil_pass_manager_create(ctx) : NULL;
    if (manager)
        anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_pass_result_t status = manager ? anvil_pass_manager_run_module(manager, module) : tree ? anvil_pass_vectorize(func) : anvil_pass_loop_vectorize(func);
    anvil_test_disable_alloc_fail(ctx);
    anvil_ctx_clear_error(ctx);
    char error[256] = {0};
    bool ok = anvil_module_verify(module, error, sizeof(error));
    *completed = status != ANVIL_PASS_RUN_ERROR;
    char *text = NULL;
    size_t length = 0;
    if (ok && *completed) {
        ok = (manager || status == ANVIL_PASS_RUN_CHANGED) && anvil_module_codegen(module, &text, &length) == ANVIL_OK &&
             has_line(text, "\t", expected);
    }
    if (!ok) {
        fprintf(stderr, "arch %d cpu %d vectorizer mode %zu allowance %zu: status %d, %s; expected %s in\n%s\n", (int)target->arch,
                (int)target->cpu, mode, allowance, (int)status, error, expected, text ? text : "");
        anvil_dump_module(stderr, module);
    }
    free(text);
    if (manager)
        anvil_pass_manager_destroy(manager);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* CPUs without the instructions: the vectorizers leave every loop and
 * tree scalar (`scalar`) or take what the CPU has (POWER7: VSX without
 * POWER8's narrowing and doubleword forms), and the result compiles. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    bool scalar;
} plain_case_t;

static const plain_case_t plain_targets[] = {
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, true},
    {ANVIL_ARCH_PPC32, 0, true},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, false},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, true},
};

static bool run_plain(const plain_case_t *plain, size_t mode)
{
    target_case_t target = {.arch = plain->arch, .cpu = plain->cpu};
    anvil_ctx_t *ctx = target_context(&target);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "plain") : NULL;
    bool tree = mode >= LV_MODES;
    anvil_func_t *func = !module ? NULL : tree ? build_tree(module, (slp_mode_t)(mode - LV_MODES)) : build_loop(module, (lv_mode_t)mode);
    anvil_pass_manager_t *manager = func && mode == LV_MINIMUM ? anvil_pass_manager_create(ctx) : NULL;
    if (manager)
        anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    anvil_pass_result_t status = !func ? ANVIL_PASS_RUN_ERROR : manager ? anvil_pass_manager_run_module(manager, module)
                                                                : tree      ? anvil_pass_vectorize(func)
                                                                            : anvil_pass_loop_vectorize(func);
    char error[256] = {0};
    char *text = NULL;
    size_t length = 0;
    bool ok = status != ANVIL_PASS_RUN_ERROR && anvil_module_verify(module, error, sizeof(error)) &&
              anvil_module_codegen(module, &text, &length) == ANVIL_OK;
    if (ok && plain->scalar && !manager)
        ok = status == ANVIL_PASS_RUN_UNCHANGED;
    if (!ok)
        fprintf(stderr, "arch %d cpu %d without the instructions, mode %zu: status %d, %s %s\n", (int)plain->arch, (int)plain->cpu, mode,
                (int)status, error, ctx ? anvil_ctx_get_error(ctx) : "");
    free(text);
    if (manager)
        anvil_pass_manager_destroy(manager);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* y[i] = x[i] + (float)k with k an i64 invariant left in the body: the
 * conversion is no lane's, the loop compiles (ppc32 has no 64-bit GPR
 * splat). */
static bool check_invariant_cast(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    target_case_t target = {.arch = arch, .cpu = cpu};
    anvil_ctx_t *ctx = target_context(&target);
    anvil_module_t *module = anvil_module_create(ctx, "invariant_cast");
    anvil_type_t *f32 = anvil_type_f32(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, f32), anvil_type_ptr(ctx, f32), i64, i32};
    anvil_func_t *func = anvil_func_create(module, "shifted", anvil_type_func(ctx, anvil_type_void(ctx), params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_vectorization(func, true);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 3), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_build_load(ctx, f32, anvil_build_gep(ctx, f32, anvil_func_get_param(func, 0), &index, 1, "at"), "x");
    anvil_value_t *k = anvil_build_sitofp(ctx, anvil_func_get_param(func, 2), f32, "k");
    anvil_build_store(ctx, anvil_build_fadd(ctx, x, k, "sum"), anvil_build_gep(ctx, f32, anvil_func_get_param(func, 1), &index, 1, "out"));
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    char error[256] = {0};
    char *text = NULL;
    size_t length = 0;
    bool ok = anvil_pass_loop_vectorize(func) != ANVIL_PASS_RUN_ERROR && anvil_module_verify(module, error, sizeof(error)) &&
              anvil_module_codegen(module, &text, &length) == ANVIL_OK;
    if (!ok)
        fprintf(stderr, "invariant cast, arch %d cpu %d: %s %s\n", (int)arch, (int)cpu, error, anvil_ctx_get_error(ctx));
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* A conversion whose lanes change size without WIDEN/NARROW (<4 x f64> to
 * <4 x i32>): no table row describes it, so code generation refuses it
 * instead of printing an instruction for the result's size alone. */
static bool check_unsized_conversion(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "unsized");
    anvil_value_t *in, *out;
    bool ok = begin(module, "unsized", &in, &out) != NULL;
    anvil_type_t *doubles = anvil_type_vector(ctx, anvil_type_f64(ctx), 4), *dwords = anvil_type_vector(ctx, anvil_type_i32(ctx), 4);
    ok = ok && store_vector(ctx, anvil_build_fptosi(ctx, load_vector(ctx, doubles, in, 0), dwords, "converted"), out, 0);
    char error[256];
    char *text = NULL;
    size_t length = 0;
    ok = ok && anvil_module_verify(module, error, sizeof(error)) && anvil_module_codegen(module, &text, &length) != ANVIL_OK;
    if (!ok)
        fprintf(stderr, "a conversion of 32-byte vectors printed:\n%s\n", text ? text : "");
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* m = a[i] > m ? a[i] : m on bytes compared promoted to i32, at O2 on an
 * ARM64 CPU with scalar smax (CSSC): the select becomes smax of the
 * extensions, which still reduces in byte lanes (umaxv for zero-extended
 * bytes, whose signed order is the bytes' unsigned one). */
static bool check_narrow_reduction(bool is_signed, const char *expected)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_ARM64, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_ARM64_V8_9A);
    anvil_module_t *module = anvil_module_create(ctx, "narrow_reduction");
    anvil_type_t *byte = is_signed ? anvil_type_i8(ctx) : anvil_type_u8(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, byte), i32};
    anvil_func_t *func = anvil_func_create(module, "most", anvil_type_func(ctx, byte, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *most = anvil_build_phi(ctx, byte, "most");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *lane = anvil_build_load(ctx, byte, anvil_build_gep(ctx, byte, anvil_func_get_param(func, 0), &index, 1, "at"), "lane");
    anvil_value_t *wide_lane = is_signed ? anvil_build_sext(ctx, lane, i32, "wide") : anvil_build_zext(ctx, lane, i32, "wide");
    anvil_value_t *wide_most = is_signed ? anvil_build_sext(ctx, most, i32, "wide_most") : anvil_build_zext(ctx, most, i32, "wide_most");
    anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_cmp_gt(ctx, wide_lane, wide_most, "above"), wide_lane, wide_most, "chosen");
    anvil_value_t *next_most = anvil_build_trunc(ctx, chosen, byte, "next_most");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(most, is_signed ? anvil_const_i8(ctx, 0) : anvil_const_u8(ctx, 0), func->entry);
    anvil_phi_add_incoming(most, next_most, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, most);
    anvil_pass_manager_t *manager = anvil_pass_manager_create(ctx);
    anvil_pass_manager_set_level(manager, ANVIL_OPT_STANDARD);
    char *text = NULL;
    size_t length = 0;
    bool ok = anvil_pass_manager_run_module(manager, module) != ANVIL_PASS_RUN_ERROR && anvil_module_codegen(module, &text, &length) == ANVIL_OK &&
              has_line(text, "\t", expected);
    if (!ok)
        fprintf(stderr, "narrow reduction (signed %d): no %s in\n%s\n", (int)is_signed, expected, text ? text : "");
    free(text);
    anvil_pass_manager_destroy(manager);
    anvil_ctx_destroy(ctx);
    return ok;
}

/* Allocation failing after `allowance` successes: the module is either
 * refused or valid, and printing it either fails or completes. */
static bool run_failing(const target_case_t *target, size_t allowance, bool *completed)
{
    anvil_ctx_t *ctx = target_context(target);
    if (!ctx)
        return true;
    anvil_test_fail_alloc_after(ctx, allowance);
    anvil_module_t *module = anvil_module_create(ctx, "lane_ops");
    bool built = module && build_module(module);
    anvil_test_disable_alloc_fail(ctx);
    char error[256];
    bool ok = !built || anvil_module_verify(module, error, sizeof(error));
    if (built) {
        char *text = NULL;
        size_t length = 0;
        anvil_test_fail_alloc_after(ctx, allowance);
        *completed = anvil_module_codegen(module, &text, &length) == ANVIL_OK;
        anvil_test_disable_alloc_fail(ctx);
        free(text);
    }
    anvil_ctx_destroy(ctx);
    return ok;
}

/* At 256 bits (AVX2): fneg(fabs) of eight singles builds its masks and
 * applies them in YMM registers. */
static bool check_wide_sign(anvil_arch_t arch)
{
    const target_case_t target = {arch, ANVIL_CPU_X86_64_HASWELL, {0}, {0}, {0}};
    anvil_ctx_t *ctx = target_context(&target);
    anvil_module_t *module = ctx ? anvil_module_create(ctx, "wide_sign") : NULL;
    anvil_value_t *in, *out;
    anvil_type_t *singles = ctx ? anvil_type_vector(ctx, anvil_type_f32(ctx), 8) : NULL;
    bool ok = module && begin(module, "wide_sign", &in, &out) &&
              store_vector(ctx, anvil_build_fneg(ctx, anvil_build_fabs(ctx, load_vector(ctx, singles, in, 0), "magnitude"), "negated"), out, 0);
    char *text = NULL;
    size_t length = 0;
    ok = ok && anvil_module_codegen(module, &text, &length) == ANVIL_OK;
    const char *expected[] = {"vpsrld $1, %ymm", "vandps %ymm", "vpslld $31, %ymm", "vxorps %ymm"};
    for (size_t at = 0; ok && at < sizeof(expected) / sizeof(expected[0]); at++) {
        if (!has_line(text, "\t", expected[at])) {
            fprintf(stderr, "arch %d 256-bit signs: no %s in\n%s\n", (int)arch, expected[at], text);
            ok = false;
        }
    }
    free(text);
    anvil_ctx_destroy(ctx);
    return ok;
}

int main(void)
{
    bool ok = check_types();
    for (size_t at = 0; at < sizeof(targets) / sizeof(targets[0]); at++)
        ok = check_target(&targets[at]) && ok;
    for (size_t at = 0; at < sizeof(targets) / sizeof(targets[0]); at++) {
        for (size_t mode = 0; mode < LV_MODES + SLP_MODES; mode++) {
            bool completed = false;
            ok = run_vectorizer(&targets[at], mode, SIZE_MAX, &completed) && ok;
            /* The pipeline under failing allocation is the pass manager's
             * own test. */
            for (size_t allowance = 0; ok && mode != LV_MINIMUM && allowance < 20000; allowance++) {
                ok = run_vectorizer(&targets[at], mode, allowance, &completed);
                if (completed)
                    break;
            }
        }
    }
    for (size_t at = 0; at < sizeof(plain_targets) / sizeof(plain_targets[0]); at++) {
        for (size_t mode = 0; mode < LV_MODES + SLP_MODES; mode++)
            ok = run_plain(&plain_targets[at], mode) && ok;
    }
    ok = check_invariant_cast(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8) && ok;
    ok = check_invariant_cast(ANVIL_ARCH_X86_64, 0) && ok;
    ok = check_unsized_conversion() && ok;
    ok = check_wide_sign(ANVIL_ARCH_X86_64) && check_wide_sign(ANVIL_ARCH_X86) && ok;
    ok = check_narrow_reduction(true, "smaxv") && ok;
    ok = check_narrow_reduction(false, "umaxv") && ok;
    ok = check_scalar(ANVIL_CPU_ARM64_GENERIC, "csel", "smin") && ok;
    ok = check_scalar(ANVIL_CPU_ARM64_V8_9A, "smin", "csel") && ok;
    ok = check_scalar_gap(ANVIL_ARCH_X86_64, 0) && check_scalar_gap(ANVIL_ARCH_X86, 0) && ok;
    ok = check_scalar_gap(ANVIL_ARCH_ARM64, 0) && check_scalar_gap(ANVIL_ARCH_ARM64, ANVIL_CPU_ARM64_V8_9A) && ok;
    ok = check_scalar_gap(ANVIL_ARCH_PPC64, 0) && check_scalar_gap(ANVIL_ARCH_PPC32, 0) && check_scalar_gap(ANVIL_ARCH_ZARCH, 0) && ok;
    for (size_t at = 0; at < sizeof(targets) / sizeof(targets[0]); at++) {
        bool completed = false;
        for (size_t allowance = 0; ok && !completed && allowance < 20000; allowance++)
            ok = run_failing(&targets[at], allowance, &completed);
        ok = ok && completed;
    }
    printf("lane_ops_regression: %s\n", ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}
