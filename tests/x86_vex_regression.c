/* x86 SSE printing by CPU: with AVX every SSE instruction takes its VEX
 * form, three-operand arithmetic needs no copy into the destination,
 * 256-bit vectors live in YMM registers, vzeroupper precedes every call and
 * return of a function that wrote them, and a YMM value lives across a call
 * in memory (the Win64 callee-saved xmm6 to xmm15 keep only 128 bits); a
 * sibling call clears the upper halves before its jump.  The 256-bit lane
 * forms by CPU: AVX2 broadcasts and per-lane shifts, AVX
 * (Sandy Bridge) FP splats by a shuffle and vinsertf128, reductions from
 * the upper half down, one vcmpps per FCMP predicate, unsigned compares by
 * max and equality, FMA3.  Conversions in VEX form, and the unsigned
 * conversion from 2^63 up leaves its source intact.  Without AVX the
 * legacy forms stay.  x86-64 and i386; on i386 the SSE encoding and the
 * vector instructions follow the MIR's CPU features, whatever the entry
 * point that prints it.  A vector load read only by a lane operation is
 * its memory operand: at any address in VEX form, with stated 16-byte
 * alignment in legacy form. */
#include <anvil/anvil.h>
#include <anvil/anvil_opt.h>
#include <anvil/anvil_x86_mir.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asm_text.h"

static int failures;

static void check(bool condition, const char *message, const char *assembly)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s\n%s\n", message, assembly ? assembly : "(no assembly)");
        failures++;
    }
}

static anvil_ctx_t *context_for(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_abi_t abi)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx && ((cpu && anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) || (abi != ANVIL_ABI_DEFAULT && anvil_ctx_set_abi(ctx, abi) != ANVIL_OK))) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    return ctx;
}

static char *generate(anvil_module_t *module)
{
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        return NULL;
    }
    return assembly;
}

/* double reverse_subtract(double a, double b) { return b - a; } */
static char *reverse_subtract(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = context_for(arch, cpu, ANVIL_ABI_DEFAULT);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "vex");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {f64, f64};
    anvil_func_t *func = anvil_func_create(module, "reverse_subtract", anvil_type_func(ctx, f64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_ret(ctx, anvil_build_fsub(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 0), "difference"));
    char *assembly = generate(module);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* void keep(v8f *p, v8f *q) { v8f v = *p + *p; touch(); *q = v; } */
static char *wide_across_call(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_abi_t abi)
{
    anvil_ctx_t *ctx = context_for(arch, cpu, abi);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "wide");
    anvil_type_t *f32 = anvil_type_f32(ctx), *vector = anvil_type_vector(ctx, f32, 8);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *void_type = anvil_type_void(ctx);
    anvil_type_t *params[] = {pointer, pointer};
    anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, void_type, NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, "keep", anvil_type_func(ctx, void_type, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *value = anvil_build_load(ctx, vector, anvil_func_get_param(func, 0), "value");
    anvil_value_t *sum = anvil_build_fadd(ctx, value, value, "sum");
    anvil_value_t *result = NULL;
    bool built = anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "", &result);
    built = built && anvil_build_store(ctx, sum, anvil_func_get_param(func, 1));
    anvil_build_ret_void(ctx);
    char *assembly = built ? generate(module) : NULL;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* The register the `nth` vector load (vmovups from memory) writes, into
 * `out`. */
static bool load_register(const char *assembly, int nth, char *out, size_t size)
{
    const char *at = assembly;
    for (int found = 0; at && (at = strstr(at, "\tvmovups (")) != NULL; at++, found++) {
        const char *name = strstr(at, "), ");
        const char *end = name ? strchr(name, '\n') : NULL;
        if (found < nth)
            continue;
        if (!end || (size_t)(end - name - 3) >= size)
            return false;
        memcpy(out, name + 3, (size_t)(end - name - 3));
        out[end - name - 3] = '\0';
        return true;
    }
    return false;
}

typedef enum {
    LANES_SPLAT_ADD,  /* out = a + splat(x) */
    LANES_REDUCE,     /* *sum = reduce_add(a) */
    LANES_SHIFT,      /* out = a << b, each lane by its own count */
    LANES_SHR,        /* out = a >> b, logical */
    LANES_SAR,        /* out = a >> b, arithmetic */
    LANES_FCMP,       /* out = fcmp(a, b) ? a : b */
    LANES_UGT,        /* out = a u> b ? a : b */
    LANES_FMA,        /* out = a * b + out */
} lanes_kind_t;

/* void lanes(v8 *a, v8 *b, v8 *out, E x, E *sum) over 8 lanes of f32, or
 * of i32 (u32 for the unsigned compare), the body by `kind`. */
static char *lanes(anvil_arch_t arch, anvil_cpu_model_t cpu, lanes_kind_t kind, bool floating, anvil_fcmp_pred_t predicate)
{
    anvil_ctx_t *ctx = context_for(arch, cpu, ANVIL_ABI_DEFAULT);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "lanes");
    anvil_type_t *element = floating ? anvil_type_f32(ctx) : kind == LANES_UGT ? anvil_type_u32(ctx) : anvil_type_i32(ctx);
    anvil_type_t *vector = anvil_type_vector(ctx, element, 8);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *void_type = anvil_type_void(ctx);
    anvil_type_t *params[] = {pointer, pointer, pointer, element, anvil_type_ptr(ctx, element)};
    anvil_func_t *func = anvil_func_create(module, "lanes", anvil_type_func(ctx, void_type, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_func_set_fp_reassociation(func, true);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *out = anvil_func_get_param(func, 2);
    anvil_value_t *a = anvil_build_load(ctx, vector, anvil_func_get_param(func, 0), "a");
    anvil_value_t *b = anvil_build_load(ctx, vector, anvil_func_get_param(func, 1), "b");
    anvil_value_t *result = NULL;
    switch (kind) {
    case LANES_SPLAT_ADD: {
        anvil_value_t *splat = anvil_build_splat(ctx, anvil_func_get_param(func, 3), vector, "splat");
        result = floating ? anvil_build_fadd(ctx, a, splat, "sum") : anvil_build_add(ctx, a, splat, "sum");
        break;
    }
    case LANES_REDUCE: {
        anvil_value_t *sum = anvil_build_reduce(ctx, floating ? ANVIL_OP_REDUCE_FADD : ANVIL_OP_REDUCE_ADD, a, "sum");
        out = anvil_func_get_param(func, 4);
        result = sum;
        break;
    }
    case LANES_SHIFT:
        result = anvil_build_shl(ctx, a, b, "shifted");
        break;
    case LANES_SHR:
        result = anvil_build_shr(ctx, a, b, "shifted");
        break;
    case LANES_SAR:
        result = anvil_build_sar(ctx, a, b, "shifted");
        break;
    case LANES_FCMP:
        result = anvil_build_select(ctx, anvil_build_fcmp(ctx, predicate, a, b, "mask"), a, b, "chosen");
        break;
    case LANES_UGT:
        result = anvil_build_select(ctx, anvil_build_cmp_ugt(ctx, a, b, "mask"), a, b, "chosen");
        break;
    case LANES_FMA:
        result = anvil_build_fma(ctx, a, b, anvil_build_load(ctx, vector, out, "c"), "fused");
        break;
    }
    bool built = result && anvil_build_store(ctx, result, out);
    anvil_build_ret_void(ctx);
    char *assembly = built ? generate(module) : NULL;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* to(from x) { return (to)x; } by `op`: ANVIL_OP_FPTOUI, ANVIL_OP_UITOFP
 * or ANVIL_OP_FPEXT. */
static char *convert(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_op_t op, anvil_type_t *(*from_type)(anvil_ctx_t *),
                     anvil_type_t *(*to_type)(anvil_ctx_t *))
{
    anvil_ctx_t *ctx = context_for(arch, cpu, ANVIL_ABI_DEFAULT);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "convert");
    anvil_type_t *from = from_type(ctx), *to = to_type(ctx);
    anvil_type_t *params[] = {from};
    anvil_func_t *func = anvil_func_create(module, "convert", anvil_type_func(ctx, to, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_value_t *result = op == ANVIL_OP_FPTOUI   ? anvil_build_fptoui(ctx, x, to, "converted")
                            : op == ANVIL_OP_UITOFP ? anvil_build_uitofp(ctx, x, to, "converted")
                                                    : anvil_build_fpext(ctx, x, to, "converted");
    bool built = result && anvil_build_ret(ctx, result);
    char *assembly = built ? generate(module) : NULL;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* void store_then_touch(v8f *p, v8f *q) { *q = *p + *p; touch(); }
 * optimized, so the call becomes a sibling call. */
static char *wide_then_tail_call(anvil_arch_t arch, anvil_abi_t abi)
{
    anvil_ctx_t *ctx = context_for(arch, ANVIL_CPU_X86_64_HASWELL, abi);
    if (!ctx || anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_module_t *module = anvil_module_create(ctx, "tail");
    anvil_type_t *f32 = anvil_type_f32(ctx), *vector = anvil_type_vector(ctx, f32, 8);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *void_type = anvil_type_void(ctx);
    anvil_type_t *params[] = {pointer, pointer};
    anvil_func_t *touch = anvil_func_declare(module, "touch", anvil_type_func(ctx, void_type, NULL, 0, false));
    anvil_func_t *func = anvil_func_create(module, "store_then_touch", anvil_type_func(ctx, void_type, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *value = anvil_build_load(ctx, vector, anvil_func_get_param(func, 0), "value");
    bool built = anvil_build_store(ctx, anvil_build_fadd(ctx, value, value, "sum"), anvil_func_get_param(func, 1));
    anvil_value_t *result = NULL;
    built = built && anvil_build_call_checked(ctx, anvil_func_get_value(touch), NULL, 0, "", &result);
    anvil_build_ret_void(ctx);
    char *assembly = built ? generate(module) : NULL;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static void test_scalar(void)
{
    char *assembly = reverse_subtract(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL);
    check(assembly && strstr(assembly, "\tvsubsd %xmm0, %xmm1, %xmm0\n") && !strstr(assembly, "movap"),
          "x86-64 AVX: b - a in one three-operand instruction", assembly);
    free(assembly);
    assembly = reverse_subtract(ANVIL_ARCH_X86_64, 0);
    check(assembly && has_line(assembly, "\tsubsd", NULL) && !strstr(assembly, "vsubsd"), "x86-64 without AVX: the legacy form", assembly);
    free(assembly);
    assembly = reverse_subtract(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL);
    check(assembly && has_line(assembly, "\tvsubsd", NULL) && !has_line(assembly, "\tsubsd", NULL) && !has_line(assembly, "\tmovs", NULL),
          "i386 AVX: VEX forms only", assembly);
    free(assembly);
    assembly = reverse_subtract(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4);
    check(assembly && has_line(assembly, "\tsubsd", NULL) && !strstr(assembly, "vsubsd"), "i386 SSE2: the legacy form", assembly);
    free(assembly);
}

static void test_wide(anvil_arch_t arch, anvil_abi_t abi, const char *label)
{
    char message[160];
    char *assembly = wide_across_call(arch, ANVIL_CPU_X86_64_HASWELL, abi);
    const char *call = assembly ? strstr(assembly, "\tcall") : NULL;
    snprintf(message, sizeof(message), "%s: 256-bit lanes in YMM registers", label);
    check(assembly && has_line(assembly, "\tvaddps", "%ymm") && has_line(assembly, "\tvmovups", "%ymm"), message, assembly);
    snprintf(message, sizeof(message), "%s: vzeroupper before the call and the return", label);
    check(assembly && strstr(assembly, "\tvzeroupper\n\tcall") && count_lines(assembly, "\tvzeroupper", NULL) == 2, message, assembly);
    /* The sum lives across the call in its spill slot: a reload follows. */
    snprintf(message, sizeof(message), "%s: the YMM value reloaded after the call", label);
    check(call && has_line(call, "\tvmovups", "), %ymm"), message, assembly);
    snprintf(message, sizeof(message), "%s: no legacy SSE form", label);
    check(assembly && !has_line(assembly, "\tmovups", NULL) && !has_line(assembly, "\tmovaps", NULL) && !has_line(assembly, "\taddps", NULL), message,
          assembly);
    free(assembly);
}

/* A sibling call leaves the function as a return does: vzeroupper before
 * its jump, after the last YMM instruction. */
static void test_tail_call(anvil_arch_t arch, anvil_abi_t abi, const char *label)
{
    char message[160];
    char *assembly = wide_then_tail_call(arch, abi);
    const char *jump = assembly ? strstr(assembly, "\tjmp ") : NULL;
    while (jump && !strstr(jump, "touch"))
        jump = strstr(jump + 1, "\tjmp ");
    const char *clear = NULL;
    for (const char *at = assembly; jump && (at = strstr(at, "\tvzeroupper\n")) != NULL && at < jump; at++)
        clear = at;
    bool clean = clear != NULL;
    for (const char *at = clear; clean && at < jump && (at = strstr(at, "%ymm")) != NULL && at < jump; at++)
        clean = false;
    snprintf(message, sizeof(message), "%s: vzeroupper after the YMM code, before the sibling call's jump", label);
    check(jump && strstr(jump, "touch") && clean && has_line(assembly, "\tvaddps", "%ymm"), message, assembly);
    free(assembly);
}

/* The 256-bit lane forms on Haswell (AVX2, FMA3) and Sandy Bridge (AVX:
 * FP lanes only at 256 bits). */
static void test_lanes(anvil_arch_t arch, const char *label)
{
    char message[160];
    char *assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_SPLAT_ADD, true, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: an FP splat broadcasts from the register", label);
    check(assembly && has_line(assembly, "\tvbroadcastss %xmm", "%ymm") && has_line(assembly, "\tvaddps", "%ymm"), message, assembly);
    free(assembly);
    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_SPLAT_ADD, false, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: an integer splat moves to a vector register, then broadcasts", label);
    check(assembly && has_line(assembly, "\tvmovd", "%xmm") && has_line(assembly, "\tvpbroadcastd %xmm", "%ymm") && has_line(assembly, "\tvpaddd", "%ymm"),
          message, assembly);
    free(assembly);
    assembly = lanes(arch, ANVIL_CPU_X86_64_SANDYBRIDGE, LANES_SPLAT_ADD, true, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX: an FP splat shuffles the low half and inserts it above", label);
    check(assembly && has_line(assembly, "\tvpermilps $0,", "%xmm") && has_line(assembly, "\tvinsertf128 $1,", "%ymm") &&
              has_line(assembly, "\tvaddps", "%ymm") && !strstr(assembly, "broadcast"),
          message, assembly);
    free(assembly);

    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_REDUCE, false, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: an integer reduction folds the upper half first", label);
    check(assembly && has_line(assembly, "\tvextracti128 $1, %ymm", "%xmm") && has_line(assembly, "\tvpaddd", NULL), message, assembly);
    free(assembly);
    assembly = lanes(arch, ANVIL_CPU_X86_64_SANDYBRIDGE, LANES_REDUCE, true, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX: an FP reduction folds the upper half first", label);
    check(assembly && has_line(assembly, "\tvextractf128 $1, %ymm", "%xmm") && has_line(assembly, "\tvaddps", NULL) && !strstr(assembly, "vextracti128"),
          message, assembly);
    free(assembly);

    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_SHIFT, false, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: each lane shifted by its own count", label);
    check(assembly && has_line(assembly, "\tvpsllvd", "%ymm"), message, assembly);
    free(assembly);
    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_SHR, false, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: each lane shifted right by its own count", label);
    check(assembly && has_line(assembly, "\tvpsrlvd", "%ymm"), message, assembly);
    free(assembly);
    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_SAR, false, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: each lane shifted right arithmetically by its own count", label);
    check(assembly && has_line(assembly, "\tvpsravd", "%ymm"), message, assembly);
    free(assembly);
    /* AVX alone: an FP compare's mask is integer lanes, which YMM holds only
     * with AVX2, so the vectorizers see no 256-bit compare. */
    anvil_ctx_t *ctx = context_for(arch, ANVIL_CPU_X86_64_SANDYBRIDGE, ANVIL_ABI_DEFAULT);
    anvil_type_t *f32 = ctx ? anvil_type_f32(ctx) : NULL;
    snprintf(message, sizeof(message), "%s AVX: FP compares priced at 4 f32 lanes, not at 8", label);
    check(ctx && anvil_vector_operation_cost(ctx, ANVIL_OP_FCMP, anvil_type_vector(ctx, f32, 4)) != 0 &&
              anvil_vector_operation_cost(ctx, ANVIL_OP_FCMP, anvil_type_vector(ctx, f32, 8)) == 0 &&
              anvil_vector_operation_cost(ctx, ANVIL_OP_FADD, anvil_type_vector(ctx, f32, 8)) != 0,
          message, NULL);
    anvil_ctx_destroy(ctx);

    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_UGT, false, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s AVX2: an unsigned compare by max and equality, a blend", label);
    check(assembly && has_line(assembly, "\tvpmaxud", "%ymm") && has_line(assembly, "\tvpcmpeqd", "%ymm") && has_line(assembly, "\tvpblendvb", "%ymm"),
          message, assembly);
    free(assembly);

    assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_FMA, true, ANVIL_FCMP_OEQ);
    snprintf(message, sizeof(message), "%s FMA3: one fused instruction on YMM registers", label);
    check(assembly && (has_line(assembly, "\tvfmadd213ps", "%ymm") || has_line(assembly, "\tvfmadd231ps", "%ymm")) && !has_line(assembly, "\tvmulps", NULL),
          message, assembly);
    free(assembly);

    /* The VEX predicate immediates (FALSE and TRUE fold before printing). */
    static const struct {
        anvil_fcmp_pred_t predicate;
        int immediate;
    } predicates[] = {
        {ANVIL_FCMP_OEQ, 0x0}, {ANVIL_FCMP_OLT, 0x1}, {ANVIL_FCMP_OLE, 0x2}, {ANVIL_FCMP_UNO, 0x3}, {ANVIL_FCMP_UNE, 0x4},
        {ANVIL_FCMP_UGE, 0x5}, {ANVIL_FCMP_UGT, 0x6}, {ANVIL_FCMP_ORD, 0x7}, {ANVIL_FCMP_UEQ, 0x8}, {ANVIL_FCMP_ULT, 0x9},
        {ANVIL_FCMP_ULE, 0xa}, {ANVIL_FCMP_ONE, 0xc}, {ANVIL_FCMP_OGE, 0xd}, {ANVIL_FCMP_OGT, 0xe},
    };
    for (size_t i = 0; i < sizeof(predicates) / sizeof(predicates[0]); i++) {
        char a[16] = "", b[16] = "", expected[64], blend[48];
        assembly = lanes(arch, ANVIL_CPU_X86_64_HASWELL, LANES_FCMP, true, predicates[i].predicate);
        bool loaded = load_register(assembly, 0, a, sizeof(a)) && load_register(assembly, 1, b, sizeof(b));
        snprintf(expected, sizeof(expected), "\tvcmpps $%d, %s, %s,", predicates[i].immediate, b, a);
        snprintf(blend, sizeof(blend), ", %s, %s, ", a, b);
        snprintf(message, sizeof(message), "%s AVX: FCMP predicate %d as one vcmpps $%d of a and b, a blend choosing a where it holds", label,
                 (int)predicates[i].predicate, predicates[i].immediate);
        check(assembly && loaded && has_line(assembly, expected, "%ymm") && count_lines(assembly, "\tvcmpps", NULL) == 1 && has_line(assembly, "\tvpblendvb", blend),
              message, assembly);
        free(assembly);
    }
}

/* i386: `out = b - a` over `lanes` f32 lanes (1: a scalar, by value; 0:
 * an i32's population count instead) lowered for `cpu`, allocated, printed
 * through anvil_x86_emit_mir_features with `features` (0:
 * anvil_x86_emit_mir, which names no CPU model). */
static char *i386_from_mir(anvil_cpu_model_t cpu, unsigned lanes, anvil_cpu_features_t features, bool *printed)
{
    *printed = false;
    anvil_ctx_t *ctx = context_for(ANVIL_ARCH_X86, cpu, ANVIL_ABI_DEFAULT);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "entry");
    anvil_type_t *f32 = anvil_type_f32(ctx), *void_type = anvil_type_void(ctx);
    anvil_func_t *func = NULL;
    bool built = false;
    if (lanes == 0) {
        anvil_type_t *i32 = anvil_type_i32(ctx), *params[] = {i32};
        func = anvil_func_create(module, "ones", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        built = anvil_build_ret(ctx, anvil_build_ctpop(ctx, anvil_func_get_param(func, 0), "ones"));
    } else if (lanes == 1) {
        anvil_type_t *params[] = {f32, f32};
        func = anvil_func_create(module, "difference", anvil_type_func(ctx, f32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        built = anvil_build_ret(ctx, anvil_build_fsub(ctx, anvil_func_get_param(func, 1), anvil_func_get_param(func, 0), "difference"));
    } else {
        anvil_type_t *vector = anvil_type_vector(ctx, f32, lanes), *pointer = anvil_type_ptr(ctx, vector);
        anvil_type_t *params[] = {pointer, pointer, pointer};
        func = anvil_func_create(module, "difference", anvil_type_func(ctx, void_type, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *a = anvil_build_load(ctx, vector, anvil_func_get_param(func, 0), "a");
        anvil_value_t *b = anvil_build_load(ctx, vector, anvil_func_get_param(func, 1), "b");
        built = anvil_build_store(ctx, anvil_build_fsub(ctx, b, a, "difference"), anvil_func_get_param(func, 2));
        anvil_build_ret_void(ctx);
    }
    anvil_mir_func_t *mir = built ? anvil_x86_lower_func_to_mir(func) : NULL;
    char *assembly = NULL;
    size_t length = 0;
    if (mir && anvil_x86_regalloc_mir(mir))
        *printed = features ? anvil_x86_emit_mir_features(mir, NULL, ANVIL_ABI_SYSV, ANVIL_SYNTAX_GAS, features, &assembly, &length)
                            : anvil_x86_emit_mir(mir, &assembly, &length);
    anvil_mir_func_destroy(mir);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* i386 prints the SSE encoding the MIR's allocation assumed, whatever the
 * entry point (the caller's features choose only the FP unit): a Haswell
 * MIR in VEX forms, three-operand scalar arithmetic included, and its
 * general-register rows (popcnt).  The x87 unit refuses a function holding
 * vectors. */
static void test_mir_entry(void)
{
    bool printed = false;
    char *assembly = i386_from_mir(ANVIL_CPU_X86_64_HASWELL, 8, 0, &printed);
    check(printed && has_line(assembly, "\tvsubps", "%ymm") && !has_line(assembly, "\tsubps", NULL) && !has_line(assembly, "\tmovups", NULL) &&
              has_line(assembly, "\tvzeroupper", NULL),
          "i386: a Haswell MIR prints its VEX and YMM forms through the entry point without a CPU model", assembly);
    free(assembly);
    assembly = i386_from_mir(ANVIL_CPU_X86_64_HASWELL, 1, 0, &printed);
    check(printed && has_line(assembly, "\tvsubss", NULL) && !has_line(assembly, "\tsubss", NULL) && !has_line(assembly, "\tvmovaps", NULL) &&
              !has_line(assembly, "\tvzeroupper", NULL),
          "i386: a Haswell MIR's b - a in one three-operand instruction through the entry point without a CPU model", assembly);
    free(assembly);
    assembly = i386_from_mir(ANVIL_CPU_X86_64_HASWELL, 0, 0, &printed);
    check(printed && has_line(assembly, "\tpopcntl", NULL), "i386: a Haswell MIR's population count prints popcnt through the entry point without a CPU model",
          assembly);
    free(assembly);
    assembly = i386_from_mir(ANVIL_CPU_X86_64_SKYLAKE_AVX512, 16, 0, &printed);
    check(!printed, "i386: a 512-bit vector, which no XMM or YMM register holds, is refused (by the lowering first, then by the printers)", assembly);
    free(assembly);
    assembly = i386_from_mir(ANVIL_CPU_X86_PENTIUM4, 4, anvil_cpu_model_features(ANVIL_CPU_X86_I486), &printed);
    check(!printed, "i386: the x87 unit refuses a function holding vectors", assembly);
    free(assembly);
    assembly = i386_from_mir(ANVIL_CPU_X86_PENTIUM4, 1, anvil_cpu_model_features(ANVIL_CPU_X86_I486), &printed);
    check(printed && has_line(assembly, "\tfsub", NULL), "i386: the x87 unit prints the scalar function", assembly);
    free(assembly);
    assembly = i386_from_mir(ANVIL_CPU_X86_PENTIUM4, 4, anvil_cpu_model_features(ANVIL_CPU_X86_PENTIUM4), &printed);
    check(printed && has_line(assembly, "\tsubps", "%xmm"), "i386: the SSE2 unit prints the same function", assembly);
    free(assembly);
}

/* void f(T *r, T *a, T *b) { *r = OP(*a, *b); } for a vector T of
 * `lanes` floats, *b read with `align` (0: its elements'). */
static char *vector_memory(anvil_arch_t arch, anvil_cpu_model_t cpu, size_t lanes, bool subtract, size_t align)
{
    anvil_ctx_t *ctx = context_for(arch, cpu, ANVIL_ABI_DEFAULT);
    if (!ctx)
        return NULL;
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "memory");
    anvil_type_t *vector = anvil_type_vector(ctx, anvil_type_f32(ctx), lanes), *pointer = anvil_type_ptr(ctx, vector);
    anvil_type_t *params[] = {pointer, pointer, pointer};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_memory_access_t access = {.alignment = align};
    anvil_value_t *a = anvil_build_load(ctx, vector, anvil_func_get_param(func, 1), "a");
    anvil_value_t *b = anvil_build_load_ex(ctx, vector, anvil_func_get_param(func, 2), &access, "b");
    anvil_build_store(ctx, subtract ? anvil_build_fsub(ctx, b, a, "r") : anvil_build_fadd(ctx, a, b, "r"), anvil_func_get_param(func, 0));
    anvil_build_ret_void(ctx);
    char *assembly = generate(module);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* A vector load read only by a lane operation is its memory operand: with
 * AVX at any address, an operand either side of a commutative operation
 * and the right one of another (b - a reads a); a legacy SSE operand only
 * where the access states 16-byte alignment. */
static void test_memory_operands(anvil_arch_t arch, const char *name)
{
    static const struct {
        anvil_cpu_model_t cpu;
        size_t lanes;
        bool subtract;
        size_t align;
        const char *start;
        const char *holding;
    } cases[] = {
        {ANVIL_CPU_X86_64_HASWELL, 4, false, 0, "\tvaddps (", "%xmm"},
        {ANVIL_CPU_X86_64_HASWELL, 8, false, 0, "\tvaddps (", "%ymm"},
        {ANVIL_CPU_X86_64_SANDYBRIDGE, 8, false, 0, "\tvaddps (", "%ymm"},
        {ANVIL_CPU_X86_64_HASWELL, 4, true, 0, "\tvsubps (", "%xmm"},
        {ANVIL_CPU_GENERIC, 4, false, 16, "\taddps (", "%xmm"},
        {ANVIL_CPU_GENERIC, 4, false, 0, "\taddps %", "%xmm"},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        char *assembly = vector_memory(arch, cases[c].cpu, cases[c].lanes, cases[c].subtract, cases[c].align);
        char message[160];
        snprintf(message, sizeof(message), "%s case %zu: `%s` holding `%s`", name, c, cases[c].start + 1, cases[c].holding);
        bool folded = cases[c].start[strlen(cases[c].start) - 1] == '(';
        /* b - a reads a, the second parameter, from memory. */
        bool reads_a = !cases[c].subtract || arch != ANVIL_ARCH_X86_64 || has_line(assembly, "\tvsubps (%rsi)", NULL);
        check(assembly && has_line(assembly, cases[c].start, cases[c].holding) && (folded || !has_line(assembly, "\taddps (", NULL)) && reads_a, message,
              assembly);
        free(assembly);
    }
}

static void test_conversions(void)
{
    /* x86-64 from 2^63 up: x - 2^63 goes to the temporary, the source
     * register is not rewritten (no add restoring it). */
    char *assembly = convert(ANVIL_ARCH_X86_64, 0, ANVIL_OP_FPTOUI, anvil_type_f64, anvil_type_u64);
    check(assembly && has_line(assembly, "\tsubsd", "(%rip)") && !has_line(assembly, "\taddsd", NULL) && has_line(assembly, "\tcvttsd2si", NULL),
          "x86-64 SSE: double to u64 subtracts 2^63 from the pool into the temporary", assembly);
    free(assembly);
    assembly = convert(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_FPTOUI, anvil_type_f64, anvil_type_u64);
    check(assembly && has_line(assembly, "\tvsubsd", "(%rip)") && has_line(assembly, "\tvcvttsd2si", NULL) && !has_line(assembly, "\tcvt", NULL),
          "x86-64 AVX: double to u64 in VEX forms", assembly);
    free(assembly);
    assembly = convert(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_UITOFP, anvil_type_u64, anvil_type_f64);
    check(assembly && has_line(assembly, "\tvcvtsi2sdq", NULL) && !has_line(assembly, "\tcvt", NULL), "x86-64 AVX: u64 to double in VEX forms", assembly);
    free(assembly);
    assembly = convert(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_FPEXT, anvil_type_f32, anvil_type_f64);
    check(assembly && has_line(assembly, "\tvcvtss2sd", NULL) && !has_line(assembly, "\txorps", NULL), "x86-64 AVX: float to double without zeroing first",
          assembly);
    free(assembly);
    assembly = convert(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, ANVIL_OP_FPTOUI, anvil_type_f64, anvil_type_u32);
    check(assembly && has_line(assembly, "\tvcvttsd2si", NULL) && !has_line(assembly, "\tcvt", NULL) && !has_line(assembly, "\tadds", NULL),
          "i386 AVX: double to u32 in VEX forms", assembly);
    free(assembly);
}

int main(void)
{
    test_scalar();
    test_wide(ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 SysV");
    test_wide(ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "x86-64 Win64");
    test_wide(ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386");
    test_tail_call(ANVIL_ARCH_X86_64, ANVIL_ABI_SYSV, "x86-64 SysV");
    test_tail_call(ANVIL_ARCH_X86_64, ANVIL_ABI_WIN64, "x86-64 Win64");
    test_tail_call(ANVIL_ARCH_X86, ANVIL_ABI_DEFAULT, "i386");
    test_lanes(ANVIL_ARCH_X86_64, "x86-64");
    test_lanes(ANVIL_ARCH_X86, "i386");
    test_memory_operands(ANVIL_ARCH_X86_64, "x86-64");
    test_memory_operands(ANVIL_ARCH_X86, "i386");
    test_conversions();
    test_mir_entry();
    if (failures)
        fprintf(stderr, "x86_vex_regression: %d failures\n", failures);
    else
        printf("x86_vex_regression: all checks passed\n");
    return failures ? 1 : 0;
}
