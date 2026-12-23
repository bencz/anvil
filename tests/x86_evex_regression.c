/* x86 AVX-512 forms on xmm and ymm registers.  With AVX-512 F, VL, BW and
 * DQ the x86-64 allocator takes xmm16 to xmm31 after the ABI's sixteen,
 * and every instruction naming one prints its EVEX form: the bitwise
 * operations as vpandq/vporq/vpxorq, a lane compare into the mask
 * register expanded by vpmovm2*, a select by vpmovb2m and vpblendmb, a
 * mask's any-lane test by vpmovb2m and kmovd, a masked access under the
 * mask register, all ones by vpternlogd; no VEX-only instruction names
 * such a register.  The AVX-512 rows: 64-bit arithmetic shifts and
 * multiplies, every integer compare predicate in one vpcmp, 64-bit
 * minimum and maximum reductions, on x86-64 and i386 (whose eight
 * registers EVEX cannot extend in 32-bit mode).  No row is wider than 256
 * bits yet, so every AVX-512 CPU vectorizes at 256 bits at most.  A CPU
 * lacking AVX-512, or any of the four subsets, keeps the VEX forms and
 * sixteen registers. */
#include <anvil/anvil.h>
#include <anvil/anvil_internal.h>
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

/* A context for `arch` and `cpu` without `missing` (0: none). */
static anvil_ctx_t *context_for(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_cpu_features_t missing)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx && (anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK || (missing && anvil_ctx_disable_feature(ctx, missing) != ANVIL_OK))) {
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

enum { PRESSURE_VECTORS = 24 };

typedef enum {
    PRESSURE_INT,      /* integer lanes, equality */
    PRESSURE_FP,       /* f32 lanes, ordered-less */
    PRESSURE_WIDENING, /* integer lanes, each also widened and accumulated */
    PRESSURE_KINDS
} pressure_kind_t;

/* void pressure(v8 *in, v8 *out, v8 *masked, E *any, v4i64 *wide):
 * PRESSURE_VECTORS vectors of 8 lanes (i32, or f32 for the FP compare)
 * loaded first, all live until each pair k, k + 1 is folded: out[k] =
 * (in[k] == in[k + 1] or ordered-less for FP) ? in[k] : in[k + 1] ^ in[k]
 * (integer lanes); the first compare's mask also reduced (*any) and
 * steering a masked store.  PRESSURE_WIDENING also sums every in[k]'s
 * lanes into the 64-bit ones of *wide (the accumulation's dword
 * extensions, whose upper half an extract takes). */
static char *pressure(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_cpu_features_t missing, pressure_kind_t kind)
{
    bool floating = kind == PRESSURE_FP;
    anvil_ctx_t *ctx = context_for(arch, cpu, missing);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "pressure");
    anvil_type_t *element = floating ? anvil_type_f32(ctx) : anvil_type_i32(ctx);
    anvil_type_t *vector = anvil_type_vector(ctx, element, 8);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *void_type = anvil_type_void(ctx);
    anvil_type_t *quads = anvil_type_vector(ctx, anvil_type_i64(ctx), 4);
    anvil_type_t *params[] = {pointer, pointer, pointer, anvil_type_ptr(ctx, anvil_type_i32(ctx)), anvil_type_ptr(ctx, quads)};
    anvil_func_t *func = anvil_func_create(module, "pressure", anvil_type_func(ctx, void_type, params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *loaded[PRESSURE_VECTORS];
    bool built = true;
    for (int k = 0; k < PRESSURE_VECTORS && built; k++) {
        anvil_value_t *index = anvil_const_i64(ctx, k);
        anvil_value_t *address = anvil_build_gep(ctx, vector, anvil_func_get_param(func, 0), &index, 1, "in.k");
        loaded[k] = anvil_build_load(ctx, vector, address, "v");
        built = loaded[k] != NULL;
    }
    anvil_value_t *first_mask = NULL, *wide = NULL;
    if (kind == PRESSURE_WIDENING)
        built = (wide = anvil_build_load(ctx, quads, anvil_func_get_param(func, 4), "start")) != NULL;
    for (int k = 0; k + 1 < PRESSURE_VECTORS && built; k++) {
        anvil_value_t *a = loaded[k], *b = loaded[k + 1];
        anvil_value_t *mask = floating ? anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, b, "mask") : anvil_build_cmp_eq(ctx, a, b, "mask");
        anvil_value_t *other = floating ? b : anvil_build_xor(ctx, a, b, "other");
        anvil_value_t *chosen = anvil_build_select(ctx, mask, a, other, "chosen");
        anvil_value_t *index = anvil_const_i64(ctx, k);
        anvil_value_t *address = anvil_build_gep(ctx, vector, anvil_func_get_param(func, 1), &index, 1, "out.k");
        built = chosen && address && anvil_build_store(ctx, chosen, address);
        if (!first_mask)
            first_mask = mask;
        if (kind == PRESSURE_WIDENING)
            built = built && (wide = anvil_build_accumulate(ctx, ANVIL_OP_ACCUM_SEXT, wide, a, "wide")) != NULL;
    }
    if (built && kind == PRESSURE_WIDENING) {
        built = anvil_build_store(ctx, wide, anvil_func_get_param(func, 4));
    }
    if (built && first_mask) {
        anvil_value_t *any = anvil_build_reduce(ctx, ANVIL_OP_REDUCE_OR, first_mask, "any");
        built = any && anvil_build_store(ctx, any, anvil_func_get_param(func, 3)) &&
                anvil_build_masked_store(ctx, loaded[PRESSURE_VECTORS - 1], anvil_func_get_param(func, 2), first_mask);
    }
    anvil_build_ret_void(ctx);
    char *assembly = built ? generate(module) : NULL;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* Whether an operand of `line` (up to its end) names xmm16 to xmm31 or
 * their ymm forms. */
static bool names_upper_register(const char *line, const char *end)
{
    for (const char *at = line; at + 6 <= end; at++) {
        if ((strncmp(at, "%xmm", 4) == 0 || strncmp(at, "%ymm", 4) == 0) && atoi(at + 4) >= 16)
            return true;
    }
    return false;
}

/* The VEX instructions without an EVEX form, and the VEX names the EVEX
 * encoding spells apart. */
static const char *const vex_only[] = {
    "\tvpcmpeq", "\tvpcmpgt", "\tvpblendvb", "\tvpmovmskb", "\tvmaskmov", "\tvpand ", "\tvpandn ", "\tvpor ", "\tvpxor ",
    "\tvmovdqu ", "\tvmovdqa ", "\tvextractf128", "\tvextracti128", "\tvinsertf128", "\tvinserti128",
};

/* Whether the assembly names an upper register in an instruction only VEX
 * encodes, or a vcmpps/vcmppd into a vector register with one. */
static bool vex_only_upper(const char *assembly)
{
    for (const char *line = assembly; line && *line; line = strchr(line, '\n') ? strchr(line, '\n') + 1 : NULL) {
        const char *end = strchr(line, '\n');
        end = end ? end : line + strlen(line);
        if (!names_upper_register(line, end))
            continue;
        for (size_t form = 0; form < sizeof(vex_only) / sizeof(vex_only[0]); form++) {
            if (strncmp(line, vex_only[form], strlen(vex_only[form])) == 0)
                return true;
        }
        if (strncmp(line, "\tvcmpp", 6) == 0 && !strstr(line, "%k"))
            return true;
    }
    return false;
}

static void check_pressure(void)
{
    for (pressure_kind_t kind = PRESSURE_INT; kind < PRESSURE_KINDS; kind++) {
        bool floating = kind == PRESSURE_FP;
        char *evex = pressure(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, kind);
        check(evex != NULL, "skylake-avx512: the pressure function generates", evex);
        if (evex) {
            check(strstr(evex, "%ymm16") && strstr(evex, "%ymm23"), "skylake-avx512: xmm16 and up are allocated", evex);
            check(!vex_only_upper(evex), "skylake-avx512: no VEX-only instruction names an upper register", evex);
            check(has_line(evex, "\tvpmovm2d %k1, %ymm", NULL), "skylake-avx512: an upper compare expands its mask register", evex);
            check(has_line(evex, floating ? "\tvcmpps $1, %ymm" : "\tvpcmpd $0, %ymm", "%k1"), "skylake-avx512: the compare writes the mask register",
                  evex);
            check(!has_line(evex, "\tvpblendmb ", NULL) || has_line(evex, "\tvpmovb2m %ymm", "%k1"),
                  "skylake-avx512: a select by the mask register takes the mask's byte signs", evex);
            if (!floating)
                check(has_line(evex, "\tvpxorq ", "%ymm"), "skylake-avx512: an upper xor is vpxorq", evex);
        }
        free(evex);
        const anvil_cpu_features_t subsets[] = {ANVIL_FEATURE_X86_AVX512VL, ANVIL_FEATURE_X86_AVX512BW, ANVIL_FEATURE_X86_AVX512DQ};
        for (size_t subset = 0; subset < sizeof(subsets) / sizeof(subsets[0]); subset++) {
            char *vex = pressure(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE_AVX512, subsets[subset], kind);
            check(vex && !strstr(vex, "%ymm16") && !strstr(vex, "%k1"), "skylake-avx512 lacking a subset: sixteen registers, VEX forms", vex);
            free(vex);
        }
        char *haswell = pressure(ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 0, kind);
        check(haswell && !strstr(haswell, "%ymm16") && !strstr(haswell, "%k1"), "haswell: sixteen registers, VEX forms", haswell);
        free(haswell);
        char *i386 = pressure(ANVIL_ARCH_X86, ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, kind);
        check(i386 && !strstr(i386, "%ymm8") && !strstr(i386, "%ymm16"), "i386 skylake-avx512: eight registers", i386);
        free(i386);
    }
}

/* The AVX-512 rows' prices by CPU: 64-bit arithmetic shifts (per lane and
 * by one count), multiplies, unsigned compares, minimum and maximum
 * reductions, and the 32-bit compares with no one-instruction VEX form. */
static void check_rows(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        anvil_cpu_features_t missing;
        bool evex;
    } cpus[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, true},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_ZEN4, 0, true},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE_AVX512, ANVIL_FEATURE_X86_AVX512VL, false},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_SKYLAKE_AVX512, ANVIL_FEATURE_X86_AVX512DQ, false},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, 0, false},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, true},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, 0, false},
    };
    for (size_t entry = 0; entry < sizeof(cpus) / sizeof(cpus[0]); entry++) {
        anvil_ctx_t *ctx = context_for(cpus[entry].arch, cpus[entry].cpu, cpus[entry].missing);
        check(ctx != NULL, "context for the rows", NULL);
        if (!ctx)
            continue;
        bool i386 = cpus[entry].arch == ANVIL_ARCH_X86, evex = cpus[entry].evex;
        anvil_type_t *quads = anvil_type_vector(ctx, anvil_type_i64(ctx), 4), *unsigned_quads = anvil_type_vector(ctx, anvil_type_u64(ctx), 4);
        char message[160];
        snprintf(message, sizeof(message), "rows on cpu %d (arch %d, missing %llx)", (int)cpus[entry].cpu, (int)cpus[entry].arch,
                 (unsigned long long)cpus[entry].missing);
        check((anvil_vector_shape_cost(ctx, ANVIL_OP_SAR, quads, ANVIL_VECTOR_SHAPE_LANES) != 0) == evex, message, "64-bit lane shift");
        /* i386 takes no 64-bit reduction result (a register pair); a count
         * in a pair counts by its low word (`vmovd` of it). */
        check((anvil_vector_shape_cost(ctx, ANVIL_OP_SAR, quads, ANVIL_VECTOR_SHAPE_UNIFORM) != 0) == evex, message, "64-bit uniform shift");
        check((anvil_vector_shape_cost(ctx, ANVIL_OP_MUL, quads, ANVIL_VECTOR_SHAPE_LANES) != 0) == evex, message, "64-bit multiply");
        check((anvil_vector_shape_cost(ctx, ANVIL_OP_CMP_ULT, unsigned_quads, ANVIL_VECTOR_SHAPE_LANES) != 0) == evex, message, "64-bit unsigned compare");
        check((anvil_vector_shape_cost(ctx, ANVIL_OP_REDUCE_UMAX, unsigned_quads, ANVIL_VECTOR_SHAPE_LANES) != 0) == (evex && !i386), message,
              "64-bit maximum");
        unsigned greater = anvil_vector_shape_cost(ctx, ANVIL_OP_CMP_UGT, anvil_type_vector(ctx, anvil_type_u32(ctx), 8), ANVIL_VECTOR_SHAPE_LANES);
        check(evex ? greater == 2 : greater == 3, message, "32-bit unsigned greater-than: one compare and its expansion");
        anvil_ctx_destroy(ctx);
    }
}

/* void rows(v *a, v *b, v *out) for one AVX-512 row, printed. */
static char *row(anvil_arch_t arch, anvil_cpu_model_t cpu, anvil_op_t op)
{
    anvil_ctx_t *ctx = context_for(arch, cpu, 0);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "row");
    bool quads = op != ANVIL_OP_CMP_NE;
    anvil_type_t *element = quads ? anvil_type_u64(ctx) : anvil_type_i32(ctx);
    anvil_type_t *vector = anvil_type_vector(ctx, element, quads ? 4 : 8);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *void_type = anvil_type_void(ctx);
    anvil_type_t *params[] = {pointer, pointer, pointer};
    anvil_func_t *func = anvil_func_create(module, "row", anvil_type_func(ctx, void_type, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *a = anvil_build_load(ctx, vector, anvil_func_get_param(func, 0), "a");
    anvil_value_t *b = anvil_build_load(ctx, vector, anvil_func_get_param(func, 1), "b");
    anvil_value_t *result = NULL;
    switch (op) {
    case ANVIL_OP_SAR:
        result = anvil_build_sar(ctx, a, b, "shifted");
        break;
    case ANVIL_OP_MUL:
        result = anvil_build_mul(ctx, a, b, "product");
        break;
    case ANVIL_OP_CMP_ULT:
        result = anvil_build_select(ctx, anvil_build_cmp_ult(ctx, a, b, "mask"), a, b, "least");
        break;
    default:
        result = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, a, b, "mask"), a, b, "chosen");
        break;
    }
    bool built = result && anvil_build_store(ctx, result, anvil_func_get_param(func, 2));
    anvil_build_ret_void(ctx);
    char *assembly = built ? generate(module) : NULL;
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

static void check_printed_rows(void)
{
    static const struct {
        anvil_op_t op;
        const char *start, *holding;
    } rows[] = {
        {ANVIL_OP_SAR, "\tvpsravq ", "%ymm"},
        {ANVIL_OP_MUL, "\tvpmullq ", "%ymm"},
        {ANVIL_OP_CMP_ULT, "\tvpcmpuq $1, %ymm", "%k1"},
        {ANVIL_OP_CMP_NE, "\tvpcmpd $4, %ymm", "%k1"},
    };
    const anvil_arch_t arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86};
    for (size_t arch = 0; arch < sizeof(arches) / sizeof(arches[0]); arch++) {
        for (size_t entry = 0; entry < sizeof(rows) / sizeof(rows[0]); entry++) {
            char *assembly = row(arches[arch], ANVIL_CPU_X86_64_SKYLAKE_AVX512, rows[entry].op);
            check(assembly && has_line(assembly, rows[entry].start, rows[entry].holding), rows[entry].start, assembly);
            if (assembly && rows[entry].holding && strcmp(rows[entry].holding, "%k1") == 0)
                check(has_line(assembly, rows[entry].op == ANVIL_OP_CMP_NE ? "\tvpmovm2d %k1, %ymm" : "\tvpmovm2q %k1, %ymm", NULL),
                      "the compare's mask register expanded into lanes", assembly);
            free(assembly);
        }
    }
}

static void check_register_count(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        anvil_cpu_features_t missing;
        unsigned vectors;
    } cases[] = {
        {ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, 32},
        {ANVIL_CPU_X86_64_SKYLAKE_AVX512, ANVIL_FEATURE_X86_AVX512BW, 16},
        {ANVIL_CPU_X86_64_HASWELL, 0, 16},
    };
    for (size_t entry = 0; entry < sizeof(cases) / sizeof(cases[0]); entry++) {
        anvil_ctx_t *ctx = context_for(ANVIL_ARCH_X86_64, cases[entry].cpu, cases[entry].missing);
        check(ctx && anvil_ctx_register_count(ctx, ANVIL_REGISTERS_VECTOR) == cases[entry].vectors, "x86-64 vector register count by CPU", NULL);
        check(ctx && anvil_ctx_register_count(ctx, ANVIL_REGISTERS_GENERAL) == 16u, "x86-64 general register count", NULL);
        anvil_ctx_destroy(ctx);
    }
}

/* The vectorizers' width: 256 bits on every AVX-512 CPU, whatever the
 * tuning or a width limit asks, while no row is wider. */
static void check_widths(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        anvil_cpu_features_t missing;
        size_t limit, bytes;
    } cases[] = {
        {ANVIL_CPU_X86_64_ZEN4, 0, 0, 32},
        {ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, 0, 32},
        {ANVIL_CPU_X86_64_SKYLAKE_AVX512, 0, 64, 32},
        {ANVIL_CPU_X86_64_HASWELL, 0, 64, 32},
    };
    for (size_t entry = 0; entry < sizeof(cases) / sizeof(cases[0]); entry++) {
        anvil_ctx_t *ctx = context_for(ANVIL_ARCH_X86_64, cases[entry].cpu, cases[entry].missing);
        if (ctx && cases[entry].limit)
            check(anvil_ctx_set_vector_width_limit(ctx, cases[entry].limit) == ANVIL_OK, "the width limit is taken", NULL);
        check(ctx && anvil_vector_preferred_bytes(ctx, anvil_type_f32(ctx)) == cases[entry].bytes, "the vectorizers' width by CPU, tuning and limit",
              NULL);
        anvil_ctx_destroy(ctx);
    }
}

int main(void)
{
    check_pressure();
    check_rows();
    check_printed_rows();
    check_register_count();
    check_widths();
    if (failures) {
        fprintf(stderr, "x86_evex_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("x86_evex_regression: passed\n");
    return 0;
}
