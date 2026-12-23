/* ABS lowers on every integer type of every target: where the target
 * prices no instruction for it, the shared lowering writes (x ^ s) - s
 * (anvil_ir_legalize_operations), s the sign mask from x >> (w - 1), from
 * x < 0 for signed lanes without that shift, from 0 - (x >>u (w - 1)), or
 * from x >=u a broadcast sign bit for unsigned lanes.  Narrow scalars,
 * register pairs, signed and unsigned lanes, at O0 and O2; executed on
 * i386 (the lanes on a Pentium 4 and a Haswell) and on an x86-64 host;
 * legalization under allocation failure leaves valid IR. */
#include "anvil/anvil.h"
#include "anvil/anvil_cpu.h"
#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "platform/host.h"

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

typedef struct {
    anvil_arch_t arch;
    int cpu;
    const char *name;
    const char *cross;
} target_t;

typedef struct {
    anvil_type_t *(*element)(anvil_ctx_t *);
    size_t lanes;
    const char *name;
} shape_t;

enum { I8, I16, I32, I64, I8X16, I16X8, I32X4, I64X2, U8X16, U16X8, U32X4, U64X2, SHAPES };

static const shape_t shapes[SHAPES] = {
    [I8] = {anvil_type_i8, 0, "i8"},        [I16] = {anvil_type_i16, 0, "i16"},     [I32] = {anvil_type_i32, 0, "i32"},
    [I64] = {anvil_type_i64, 0, "i64"},     [I8X16] = {anvil_type_i8, 16, "i8x16"}, [I16X8] = {anvil_type_i16, 8, "i16x8"},
    [I32X4] = {anvil_type_i32, 4, "i32x4"}, [I64X2] = {anvil_type_i64, 2, "i64x2"}, [U8X16] = {anvil_type_u8, 16, "u8x16"},
    [U16X8] = {anvil_type_u16, 8, "u16x8"}, [U32X4] = {anvil_type_u32, 4, "u32x4"}, [U64X2] = {anvil_type_u64, 2, "u64x2"},
};

static anvil_ctx_t *context(anvil_arch_t arch, int cpu, anvil_opt_level_t level)
{
    anvil_ctx_t *ctx = anvil_ctx_create();
    if (!ctx || anvil_ctx_set_target(ctx, arch) != ANVIL_OK || (cpu >= 0 && anvil_ctx_set_cpu(ctx, (anvil_cpu_model_t)cpu) != ANVIL_OK)) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_ctx_set_opt_level(ctx, level);
    return ctx;
}

/* `name`(p): *p = |*p| (or *p + *p with `add`). */
static anvil_func_t *add_function(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, const shape_t *shape, bool add)
{
    anvil_type_t *type = shape->element(ctx);
    if (shape->lanes)
        type = anvil_type_vector(ctx, type, shape->lanes);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, type)};
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *value = anvil_build_load(ctx, type, anvil_func_get_param(func, 0), "value");
    anvil_value_t *result = add ? anvil_build_add(ctx, value, value, "twice") : anvil_build_abs(ctx, value, "magnitude");
    anvil_build_store(ctx, result, anvil_func_get_param(func, 0));
    anvil_build_ret_void(ctx);
    return func;
}

/* The assembly of one module holding `name` for `shape`, or NULL when
 * code generation fails. */
static char *generate(const target_t *target, anvil_opt_level_t level, const shape_t *shape, bool add)
{
    anvil_ctx_t *ctx = context(target->arch, target->cpu, level);
    if (!ctx)
        return NULL;
    anvil_module_t *module = anvil_module_create(ctx, "abs");
    add_function(ctx, module, "f", shape, add);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* Every scalar lowers; a vector lowers wherever its ADD does. */
static void test_every_type(void)
{
    static const target_t targets[] = {
        {ANVIL_ARCH_X86_64, -1, "x86-64", "x86_64-linux-gnu"},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, "x86-64 Haswell", "x86_64-linux-gnu"},
        {ANVIL_ARCH_X86, -1, "i386", "i386-linux-gnu"},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 Pentium 4", "i386-linux-gnu"},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, "i386 Haswell", "i386-linux-gnu"},
        {ANVIL_ARCH_ARM64, -1, "ARM64", "aarch64-linux-gnu"},
        {ANVIL_ARCH_PPC32, -1, "PowerPC 32", "powerpc-linux-gnu"},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8, "PowerPC 32 POWER8", "powerpc-linux-gnu"},
        {ANVIL_ARCH_PPC64, -1, "PowerPC 64", "powerpc64-linux-gnu"},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, "PowerPC 64 POWER7", "powerpc64-linux-gnu"},
        {ANVIL_ARCH_PPC64LE, -1, "PowerPC 64 LE", "powerpc64le-linux-gnu"},
        {ANVIL_ARCH_S370, -1, "S/370", NULL},
        {ANVIL_ARCH_S390, -1, "S/390", NULL},
        {ANVIL_ARCH_ZARCH, -1, "z/Architecture", NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z15, "z15", NULL},
    };
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        for (size_t s = 0; s < sizeof(shapes) / sizeof(shapes[0]); s++) {
            for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
                char *sum = shapes[s].lanes ? generate(&targets[t], levels[l], &shapes[s], true) : NULL;
                char *assembly = generate(&targets[t], levels[l], &shapes[s], false);
                char message[200];
                snprintf(message, sizeof(message), "%s %s O%d: |x| lowers where x + x does", targets[t].name, shapes[s].name, levels[l] ? 2 : 0);
                CHECK(assembly || (shapes[s].lanes && !sum), message);
                if (assembly && targets[t].cross) {
                    snprintf(message, sizeof(message), "%s %s O%d: |x| assembles", targets[t].name, shapes[s].name, levels[l] ? 2 : 0);
                    CHECK(anvil_test_host.cross_assemble(assembly, targets[t].cross) <= 0, message);
                }
                free(sum);
                free(assembly);
            }
        }
    }
}

/* The sign mask each x86 lane width takes without SSSE3's pabs*: psraw
 * and psrad shift, signed bytes compare with zero and unsigned bytes with
 * a broadcast sign bit (no byte shifts), quadwords shift logically then
 * subtract from zero (no psraq; i386 too), or compare with SSE4.2 when
 * signed.
 * PowerPC's priced form, max(x, 0 - x), wherever it has vectors (VSX),
 * doublewords from POWER8 on. */
static void test_lane_forms(void)
{
    static const struct {
        anvil_arch_t arch;
        int cpu;
        size_t shape;
        const char *form;
    } cases[] = {
        {ANVIL_ARCH_X86_64, -1, I8X16, "\tpcmpgtb "},
        {ANVIL_ARCH_X86_64, -1, U8X16, "\tpminub "},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, U8X16, "\tpminub "},
        {ANVIL_ARCH_X86_64, -1, I16X8, "\tpsraw "},
        {ANVIL_ARCH_X86_64, -1, I32X4, "\tpsrad "},
        {ANVIL_ARCH_X86_64, -1, I64X2, "\tpsrlq "},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, I64X2, "\tpsrlq "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, I32X4, "\tpabsd "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, I64X2, "\tpcmpgtq "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_NEHALEM, U64X2, "\tpsrlq "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, I32X4, "\tvpabsd "},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, I64X2, "\tvpcmpgtq "},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC64_POWER8, I16X8, "\tvmaxsh "},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, I8X16, "\tvmaxsb "},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER7, I32X4, "\tvmaxsw "},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, I64X2, "\tvmaxsd "},
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        target_t target = {cases[c].arch, cases[c].cpu, "lanes", NULL};
        char *assembly = generate(&target, ANVIL_OPT_STANDARD, &shapes[cases[c].shape], false);
        char message[160];
        snprintf(message, sizeof(message), "arch %d %s |x| takes %s", (int)cases[c].arch, shapes[cases[c].shape].name, cases[c].form + 1);
        CHECK(assembly && strstr(assembly, cases[c].form), message);
        if (assembly && !strstr(assembly, cases[c].form))
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

static const char driver[] =
    "#include <stdint.h>\n"
    "#include <string.h>\n"
    "#include <stdio.h>\n"
    "#define LANES(T, n) T __attribute__((aligned(16))) v[n]\n"
    "extern void abs8(int8_t *), abs16(int16_t *), abs32(int32_t *), abs64(int64_t *);\n"
    "extern void abs8x16(int8_t *), abs16x8(int16_t *), abs32x4(int32_t *), abs64x2(int64_t *);\n"
    "extern void uabs8x16(uint8_t *), uabs16x8(uint16_t *), uabs32x4(uint32_t *), uabs64x2(uint64_t *);\n"
    "static const int64_t inputs[] = {0, 1, -1, 5, -5, 127, -127, -128, 255, 32767, -32767, -32768, 2147483647, -2147483647,\n"
    "    -2147483647 - 1, 0x123456789ll, -0x123456789ll, INT64_MAX, INT64_MIN};\n"
    "#define N (sizeof(inputs) / sizeof(inputs[0]))\n"
    "#define WANT(T, U, x) ((T)((T)(x) < 0 ? (T)(0u - (U)(T)(x)) : (T)(x)))\n"
    "#define UWANT(T, U, x) ((U)WANT(T, U, x))\n"
    "#define SCALAR(T, U, f) for (unsigned i = 0; i < N; i++) { T x = (T)inputs[i]; f(&x); if (x != WANT(T, U, inputs[i])) { printf(#f \" %u\\n\", i); return 1; } }\n"
    "#define VECTOR(T, U, f, n) for (unsigned i = 0; i < N; i++) { LANES(T, n); for (unsigned l = 0; l < n; l++) v[l] = (T)inputs[(i + l) % N]; \\\n"
    "    f(v); for (unsigned l = 0; l < n; l++) if (v[l] != WANT(T, U, inputs[(i + l) % N])) { printf(#f \" %u %u\\n\", i, l); return 1; } }\n"
    "#define UVECTOR(T, U, f, n) for (unsigned i = 0; i < N; i++) { LANES(U, n); for (unsigned l = 0; l < n; l++) v[l] = (U)inputs[(i + l) % N]; \\\n"
    "    f(v); for (unsigned l = 0; l < n; l++) if (v[l] != UWANT(T, U, inputs[(i + l) % N])) { printf(#f \" %u %u\\n\", i, l); return 1; } }\n"
    "int main(void) {\n"
    "    SCALAR(int8_t, uint8_t, abs8) SCALAR(int16_t, uint16_t, abs16) SCALAR(int32_t, uint32_t, abs32) SCALAR(int64_t, uint64_t, abs64)\n"
    "#ifdef VECTORS\n"
    "    VECTOR(int8_t, uint8_t, abs8x16, 16) VECTOR(int16_t, uint16_t, abs16x8, 8) VECTOR(int32_t, uint32_t, abs32x4, 4)\n"
    "    VECTOR(int64_t, uint64_t, abs64x2, 2)\n"
    "    UVECTOR(int8_t, uint8_t, uabs8x16, 16) UVECTOR(int16_t, uint16_t, uabs16x8, 8) UVECTOR(int32_t, uint32_t, uabs32x4, 4)\n"
    "    UVECTOR(int64_t, uint64_t, uabs64x2, 2)\n"
    "#endif\n"
    "    return 0;\n"
    "}\n";

/* Every shape executed: on i386 the scalars on a 386 (the 64-bit one in a
 * register pair), the lanes too on a Pentium 4 and a Haswell; on an x86-64
 * host the base model's expansions (bytes compared, quadwords shifted
 * logically, unsigned bytes compared with a broadcast sign bit) and
 * Haswell's pabs* and pcmpgtq. */
static void test_execution(void)
{
    static const struct {
        anvil_arch_t arch;
        int cpu;
        const char *name;
        bool lanes;
    } models[] = {
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_I386, "i386", false},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 Pentium 4", true},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, "i386 Haswell", true},
        {ANVIL_ARCH_X86_64, -1, "x86-64", true},
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, "x86-64 Haswell", true},
    };
    static const char *names[SHAPES] = {"abs8", "abs16", "abs32", "abs64", "abs8x16", "abs16x8", "abs32x4", "abs64x2",
                                        "uabs8x16", "uabs16x8", "uabs32x4", "uabs64x2"};
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t m = 0; m < sizeof(models) / sizeof(models[0]); m++) {
        for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
            anvil_ctx_t *ctx = context(models[m].arch, models[m].cpu, levels[l]);
            if (!ctx) {
                CHECK(false, "x86 context");
                continue;
            }
            anvil_module_t *module = anvil_module_create(ctx, "abs");
            for (size_t s = 0; s < (models[m].lanes ? (size_t)SHAPES : (size_t)I8X16); s++)
                add_function(ctx, module, names[s], &shapes[s], false);
            char *assembly = NULL;
            size_t length = 0;
            char message[160];
            snprintf(message, sizeof(message), "%s O%d: |x| of every shape generates", models[m].name, levels[l] ? 2 : 0);
            bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            CHECK(generated, message);
            if (generated) {
                char source[sizeof(driver) + 64];
                snprintf(source, sizeof(source), "%s%s", models[m].lanes ? "#define VECTORS\n" : "", driver);
                snprintf(message, sizeof(message), "%s O%d: |x| of every shape computes", models[m].name, levels[l] ? 2 : 0);
                int status = models[m].arch == ANVIL_ARCH_X86 ? anvil_test_host.run_i386(assembly, source, message)
                                                              : anvil_test_host.run_x86_64(assembly, source, message);
                CHECK(status <= 0, message);
            }
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
    }
}

/* Legalization under every allocation failure, of a 64-bit |x| on
 * PowerPC 32 (register pairs) and of signed and unsigned bytes on x86-64
 * (compared with zero, with a broadcast sign bit): the function stays
 * valid, and the rewrite completes once allocation succeeds. */
static void test_allocation_of(anvil_arch_t arch, size_t shape)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 40 && !completed; allowance++) {
        anvil_ctx_t *ctx = context(arch, -1, ANVIL_OPT_NONE);
        if (!ctx)
            break;
        anvil_module_t *module = anvil_module_create(ctx, "abs");
        anvil_func_t *func = add_function(ctx, module, "f", &shapes[shape], false);
        anvil_test_fail_alloc_after(ctx, allowance);
        bool legalized = anvil_ir_legalize_operations(func);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        char error[256] = {0};
        bool valid = anvil_func_verify(func, error, sizeof(error));
        bool remains = false;
        for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
            remains = remains || instr->op == ANVIL_OP_ABS;
        completed = legalized && !remains;
        char message[320];
        snprintf(message, sizeof(message), "arch %d %s: abs legalization under allocation failure %zu: %s", (int)arch, shapes[shape].name, allowance, error);
        CHECK(valid && (legalized || remains), message);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "abs legalization completes once allocation succeeds");
}

static void test_allocation(void)
{
    static const struct {
        anvil_arch_t arch;
        size_t shape;
    } cases[] = {{ANVIL_ARCH_PPC32, I64}, {ANVIL_ARCH_X86_64, I8X16}, {ANVIL_ARCH_X86_64, U8X16}};
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++)
        test_allocation_of(cases[c].arch, cases[c].shape);
}

/* A vector ABS where the target prices neither the lane form nor the sign
 * mask's sequence (PowerPC 32 without AltiVec: no vector unit) is refused with an error, not a
 * silent false; and select(x < 0, -x, x) under each allocation failure
 * leaves a valid function and an error, or the rewritten one. */
static void test_unpriced_and_select_failures(void)
{
    anvil_ctx_t *ctx = context(ANVIL_ARCH_PPC32, -1, ANVIL_OPT_NONE);
    if (ctx) {
        anvil_module_t *module = anvil_module_create(ctx, "abs");
        anvil_func_t *func = add_function(ctx, module, "f", &shapes[I32X4], false);
        anvil_ctx_clear_error(ctx);
        bool legalized = anvil_ir_legalize_operations(func);
        CHECK(!legalized && anvil_ctx_get_last_error(ctx) == ANVIL_ERR_CODEGEN, "an unpriced vector abs is refused with an error");
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    bool completed = false;
    for (size_t allowance = 0; allowance < 60 && !completed; allowance++) {
        ctx = context(ANVIL_ARCH_PPC32, -1, ANVIL_OPT_STANDARD);
        if (!ctx)
            break;
        anvil_module_t *module = anvil_module_create(ctx, "abs");
        anvil_type_t *i64 = anvil_type_i64(ctx);
        anvil_func_t *func = anvil_func_create(module, "g", anvil_type_func(ctx, i64, &i64, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *negative = anvil_build_cmp_lt(ctx, x, anvil_const_i64(ctx, 0), "negative");
        anvil_build_ret(ctx, anvil_build_select(ctx, negative, anvil_build_neg(ctx, x, "minus"), x, "magnitude"));
        anvil_test_fail_alloc_after(ctx, allowance);
        anvil_pass_result_t status = anvil_pass_const_fold(func);
        anvil_test_disable_alloc_fail(ctx);
        anvil_ctx_clear_error(ctx);
        bool selects = false;
        for (anvil_instr_t *instr = func->entry->first; instr; instr = instr->next)
            selects = selects || instr->op == ANVIL_OP_SELECT;
        char message[160];
        snprintf(message, sizeof(message), "select abs under allocation failure %zu: a valid function, an error or the rewrite", allowance);
        CHECK(anvil_func_verify(func, NULL, 0) && (status == ANVIL_PASS_RUN_ERROR || !selects), message);
        completed = status == ANVIL_PASS_RUN_CHANGED && !selects;
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
    CHECK(completed, "the select's abs completes once allocation succeeds");
}

int main(void)
{
    test_every_type();
    test_lane_forms();
    test_execution();
    test_allocation();
    test_unpriced_and_select_failures();
    if (failures) {
        fprintf(stderr, "abs_lowering_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("abs_lowering_regression: all passed\n");
    return 0;
}
