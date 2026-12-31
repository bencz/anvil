/* FP selects read from the FP compare before them (anvil_mir_fp_select),
 * built through the API on every target: a maximum or minimum of the
 * compared values (x86 maxsd, minsd, maxss, between variables too since
 * they give the second operand for a NaN and for two zeros as C's select
 * does; PowerPC xsmaxcdp and xsmincdp by a nonzero constant only), a mask
 * of one compare choosing between other values (x86 cmpsd with andps,
 * andnps and orps, unless an arm is computed for the select alone;
 * PowerPC xxsel), and the others (two condition codes, a boolean)
 * branching around one copy.  ARM64 prints fcsel; SystemZ and the x87 FPU
 * branch.  The i386 SSE2 printers' temporary XMM4 is allocatable. */
#include "anvil/anvil.h"
#include "anvil/anvil_opt.h"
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

typedef enum {
    MAX_VARIABLES,  /* a > b ? a : b */
    MIN_FLIPPED,    /* a > b ? b : a */
    MAX_GE_BOUND,   /* a >= 2.5 ? a : 2.5 */
    MAX_GE,         /* a >= b ? a : b: +0 against -0 gives a, not a bound */
    NOT_LE,         /* !(a <= b) ? a : b: a NaN gives a, not a bound */
    RELU_FLOAT,     /* a > 0 ? a : 0 (float) */
    MASK_GREATER,   /* a > b ? c : d */
    APART,          /* a <> b ? c : d: two codes */
    ORDERED,        /* ord(a, b) ? c : d */
    UNORDERED,      /* uno(a, b) ? c : d */
    SPECULATED,     /* a > b ? c - d : c: the subtraction only for the select */
    EIGHT_LIVE,     /* eight values live together, no select */
    MASK_EIGHT_LIVE, /* eight values live at a > b compare whose operands die there, its mask select's arms read again */
    VECTOR_BOOLEAN, /* *d = k ? *b : *c of <4 x float> */
    BOOLEAN,        /* k ? c : d */
    BOOLEAN_CONSTANT, /* k ? 0.75 : d: the constant built on its own path */
    MIN_LT_BOUND_FLOAT, /* a < 2.5f ? a : 2.5f (float) */
    MAX_TWO_ZEROS   /* a > 0 ? a : 0, each zero its own constant (as copies of a body leave them) */
} shape_t;

/* Windows x64 (its printer temporary XMM5) rather than System V. */
static bool win64 = false;
/* Hexadecimal FP rather than the target's default format. */
static bool hexadecimal = false;
/* The FP environment not read (MCC's default) rather than ANVIL's. */
static bool fp_unread = false;

static char *compile(anvil_arch_t arch, anvil_cpu_model_t cpu, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx || anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK || (win64 && anvil_ctx_set_abi(ctx, ANVIL_ABI_WIN64) != ANVIL_OK) ||
        (hexadecimal && anvil_ctx_set_fp_format(ctx, ANVIL_FP_HFP) != ANVIL_OK)) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_ctx_set_fp_environment_access(ctx, !fp_unread);
    anvil_module_t *module = anvil_module_create(ctx, "fp_select");
    anvil_type_t *real = shape == RELU_FLOAT || shape == MIN_LT_BOUND_FLOAT ? anvil_type_f32(ctx) : anvil_type_f64(ctx);
    anvil_type_t *params[4] = {shape == BOOLEAN || shape == BOOLEAN_CONSTANT ? anvil_type_i32(ctx) : real, real, real, real};
    anvil_type_t *lanes = anvil_type_vector(ctx, anvil_type_f32(ctx), 4);
    if (shape == VECTOR_BOOLEAN) {
        real = anvil_type_void(ctx);
        params[0] = anvil_type_i32(ctx);
        params[1] = params[2] = params[3] = anvil_type_ptr(ctx, lanes);
    }
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, real, params, 4, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
    anvil_value_t *c = anvil_func_get_param(func, 2), *d = anvil_func_get_param(func, 3);
    anvil_value_t *bound = anvil_const_f64(ctx, 2.5), *zero = anvil_const_f32(ctx, 0.0f);
    anvil_value_t *value = NULL;
    switch (shape) {
    case MAX_VARIABLES:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, b, "c"), a, b, "v");
        break;
    case MIN_FLIPPED:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, b, "c"), b, a, "v");
        break;
    case MAX_GE_BOUND:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGE, a, bound, "c"), a, bound, "v");
        break;
    case MAX_GE:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGE, a, b, "c"), a, b, "v");
        break;
    case NOT_LE:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_UGT, a, b, "c"), a, b, "v");
        break;
    case RELU_FLOAT:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, zero, "c"), a, zero, "v");
        break;
    case MASK_GREATER:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, b, "c"), c, d, "v");
        break;
    case APART:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_ONE, a, b, "c"), c, d, "v");
        break;
    case ORDERED:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_ORD, a, b, "c"), c, d, "v");
        break;
    case UNORDERED:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_UNO, a, b, "c"), c, d, "v");
        break;
    case SPECULATED:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, b, "c"), anvil_build_fsub(ctx, c, d, "less"), c, "v");
        break;
    case EIGHT_LIVE: {
        anvil_value_t *live[8] = {
            anvil_build_fadd(ctx, a, b, "x1"), anvil_build_fmul(ctx, a, b, "x2"), anvil_build_fsub(ctx, a, b, "x3"), anvil_build_fadd(ctx, c, d, "x4"),
            anvil_build_fmul(ctx, c, d, "x5"), anvil_build_fsub(ctx, c, d, "x6"), anvil_build_fmul(ctx, a, c, "x7"), anvil_build_fmul(ctx, b, d, "x8"),
        };
        anvil_value_t *left = anvil_build_fadd(ctx, anvil_build_fmul(ctx, live[0], live[1], "p1"), anvil_build_fmul(ctx, live[2], live[3], "p2"), "s1");
        anvil_value_t *right = anvil_build_fadd(ctx, anvil_build_fmul(ctx, live[4], live[5], "p3"), anvil_build_fmul(ctx, live[6], live[7], "p4"), "s2");
        value = anvil_build_fadd(ctx, left, right, "v");
        break;
    }
    case MASK_EIGHT_LIVE: {
        anvil_value_t *x = anvil_build_fmul(ctx, a, b, "x"), *y = anvil_build_fsub(ctx, c, d, "y");
        anvil_value_t *live[6] = {
            anvil_build_fadd(ctx, a, c, "e"), anvil_build_fadd(ctx, b, d, "f"), anvil_build_fsub(ctx, a, d, "g"),
            anvil_build_fmul(ctx, c, d, "h"), anvil_build_fmul(ctx, a, c, "k"), anvil_build_fmul(ctx, b, d, "m"),
        };
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, y, "over"), live[0], live[1], "s");
        for (int k = 0; k < 6; k++)
            value = anvil_build_fadd(ctx, value, live[k], "sum");
        break;
    }
    case VECTOR_BOOLEAN: {
        anvil_value_t *k = anvil_build_cmp_ne(ctx, a, anvil_const_i32(ctx, 0), "k");
        anvil_value_t *chosen = anvil_build_select(ctx, k, anvil_build_load(ctx, lanes, b, "x"), anvil_build_load(ctx, lanes, c, "y"), "v");
        anvil_build_store(ctx, chosen, d);
        break;
    }
    case BOOLEAN:
        value = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, a, anvil_const_i32(ctx, 0), "c"), c, d, "v");
        break;
    case BOOLEAN_CONSTANT:
        value = anvil_build_select(ctx, anvil_build_cmp_ne(ctx, a, anvil_const_i32(ctx, 0), "c"), anvil_const_f64(ctx, 0.75), d, "v");
        break;
    case MIN_LT_BOUND_FLOAT: {
        anvil_value_t *limit = anvil_const_f32(ctx, 2.5f);
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, a, limit, "c"), a, limit, "v");
        break;
    }
    case MAX_TWO_ZEROS:
        value = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, a, anvil_const_f64(ctx, 0.0), "c"), a, anvil_const_f64(ctx, 0.0), "v");
        break;
    }
    if (value)
        anvil_build_ret(ctx, value);
    else
        anvil_build_ret_void(ctx);
    char *assembly = NULL;
    size_t length = 0;
    if (anvil_module_codegen(module, &assembly, &length) != ANVIL_OK) {
        fprintf(stderr, "codegen: %s\n", anvil_ctx_get_error(ctx));
        free(assembly);
        assembly = NULL;
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return assembly;
}

/* double f(const double *v, const double *w, int n): for (i < n) { x =
 * v[i], y = w[i]; up += x > 0 ? x : 0; low += x < y ? x : y; picked += x >
 * y ? y : 0.25; } return up + low + picked;  Runtime unrolling copies the
 * body; the copies hold more values than i386 has XMM registers, so
 * allocation rematerializes the zero for each reader. */
static char *compile_loop(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx || anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_ctx_set_fp_environment_access(ctx, false);
    anvil_module_t *module = anvil_module_create(ctx, "fp_select_loop");
    anvil_type_t *real = anvil_type_f64(ctx), *pointer = anvil_type_ptr(ctx, real), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {pointer, pointer, i32};
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, real, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_value_t *zero = anvil_const_f64(ctx, 0.0);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *i = anvil_build_phi(ctx, i32, "i"), *up = anvil_build_phi(ctx, real, "up");
    anvil_value_t *low = anvil_build_phi(ctx, real, "low"), *picked = anvil_build_phi(ctx, real, "picked");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, i, anvil_func_get_param(func, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *x = anvil_build_load(ctx, real, anvil_build_gep(ctx, real, anvil_func_get_param(func, 0), &i, 1, "v.i"), "x");
    anvil_value_t *y = anvil_build_load(ctx, real, anvil_build_gep(ctx, real, anvil_func_get_param(func, 1), &i, 1, "w.i"), "y");
    anvil_value_t *positive = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, zero, "above"), x, zero, "positive");
    anvil_value_t *least = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OLT, x, y, "below"), x, y, "least");
    anvil_value_t *chosen = anvil_build_select(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, x, y, "over"), y, anvil_const_f64(ctx, 0.25), "chosen");
    anvil_value_t *next_up = anvil_build_fadd(ctx, up, positive, "up.next"), *next_low = anvil_build_fadd(ctx, low, least, "low.next");
    anvil_value_t *next_picked = anvil_build_fadd(ctx, picked, chosen, "picked.next");
    anvil_value_t *next = anvil_build_add(ctx, i, anvil_const_i32(ctx, 1), "i.next");
    anvil_set_no_wrap(next, true);
    anvil_build_br(ctx, header);
    anvil_value_t *starts[] = {anvil_const_i32(ctx, 0), zero, zero, zero}, *steps[] = {next, next_up, next_low, next_picked}, *phis[] = {i, up, low, picked};
    for (int k = 0; k < 4; k++) {
        anvil_phi_add_incoming(phis[k], starts[k], anvil_func_get_entry(func));
        anvil_phi_add_incoming(phis[k], steps[k], body);
    }
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, anvil_build_fadd(ctx, anvil_build_fadd(ctx, up, low, "sum"), picked, "total"));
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

/* `shape` on `arch` and `cpu` compiles and prints a line starting with
 * `start` (and holding `holding`), or none when `present` is false (NULL
 * `start`: compiles). */
static void expect(anvil_arch_t arch, anvil_cpu_model_t cpu, const char *target, shape_t shape, const char *start, const char *holding,
                   bool present)
{
    char *assembly = compile(arch, cpu, shape);
    bool valid = assembly && (!start || has_line(assembly, start, holding) == present);
    char message[200];
    snprintf(message, sizeof(message), "%s, shape %d: %s %s", target, (int)shape, present ? "prints" : "does not print", start ? start + 1 : "(compiles)");
    CHECK(valid, message);
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
}

/* x86: the constant arm's literal load follows the select's branch, on
 * its own path. */
static void expect_constant_after_branch(anvil_arch_t arch, anvil_cpu_model_t cpu, const char *target)
{
    char *assembly = compile(arch, cpu, BOOLEAN_CONSTANT);
    const char *branch = assembly ? strstr(assembly, "\tj") : NULL;
    const char *literal = assembly ? strstr(assembly, "\tmovsd .Lf_lit") : NULL;
    char message[200];
    snprintf(message, sizeof(message), "%s: the constant arm is loaded after the branch", target);
    CHECK(branch && literal && literal > branch, message);
    if (!(branch && literal && literal > branch) && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
}

/* a > b ? c : c built without optimization (no IR pass folds the select):
 * its arms are one register, so a planned select is a copy, and the
 * compare, which it would print nowhere, still prints where the function
 * reads the FP environment (its flags), and only there: the AVX, the
 * legacy SSE2 and the POWER9 (xxsel) plans. */
static void test_same_arms(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *name, *branch_compare, *mask_compare;
        bool copies; /* the plan prints a select of one register as a copy (xxsel of two equal arms is not) */
    } targets[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, "x86-64 haswell", "\tvucomisd", "\tvcmpsd", true},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 pentium4", "\tucomisd", "\tcmpsd", true},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", "\tfcmpu", "\txscmp", false},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++)
        for (int unread = 0; unread < 2; unread++) {
            anvil_ctx_t *ctx = anvil_ctx_create_for_target(targets[t].arch, NULL);
            if (!ctx || anvil_ctx_set_cpu(ctx, targets[t].cpu) != ANVIL_OK) {
                CHECK(false, targets[t].name);
                anvil_ctx_destroy(ctx);
                return;
            }
            anvil_ctx_set_opt_level(ctx, ANVIL_OPT_NONE);
            anvil_ctx_set_fp_environment_access(ctx, !unread);
            anvil_module_t *module = anvil_module_create(ctx, "same_arms");
            anvil_type_t *f64 = anvil_type_f64(ctx), *params[3] = {f64, f64, f64};
            anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, f64, params, 3, false), ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, anvil_func_get_entry(func));
            anvil_value_t *c = anvil_func_get_param(func, 2);
            anvil_value_t *over = anvil_build_fcmp(ctx, ANVIL_FCMP_OGT, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "over");
            anvil_build_ret(ctx, anvil_build_select(ctx, over, c, c, "v"));
            char *assembly = NULL;
            size_t length = 0;
            bool compiled = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
            bool compared = compiled && (has_line(assembly, targets[t].branch_compare, NULL) || has_line(assembly, targets[t].mask_compare, NULL));
            if (!compiled || (compared != !unread && (targets[t].copies || !compared))) {
                fprintf(stderr, "[FAIL] %s, unread %d: a select of one register keeps its compare only where the FP environment is read\n%s\n",
                        targets[t].name, unread, assembly ? assembly : "");
                failures++;
            }
            free(assembly);
            anvil_module_destroy(module);
            anvil_ctx_destroy(ctx);
        }
}

/* Where the function reads the FP environment, a select raises no flag
 * its branch would not: the branch's ucomisd (fcmpu on PowerPC) raises
 * the invalid exception on a signaling NaN only, as do the quiet VEX
 * predicates (GT_OQ 30) and the legacy eq, unord, neq and ord, where
 * maxsd, minsd, the legacy lt and le and PowerPC's xscmpgtdp and
 * xscmpgedp raise it on a quiet NaN too: those keep the branch. */
static void test_quiet_compares(void)
{
    static const struct {
        anvil_arch_t arch;
        const char *name;
    } targets[] = {
        {ANVIL_ARCH_X86_64, "x86-64"},
        {ANVIL_ARCH_X86, "i386"},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_arch_t arch = targets[t].arch;
        anvil_cpu_model_t legacy = arch == ANVIL_ARCH_X86 ? ANVIL_CPU_X86_PENTIUM4 : ANVIL_CPU_X86_64_GENERIC;
        expect(arch, legacy, targets[t].name, MAX_VARIABLES, "\tmaxsd", NULL, false);
        expect(arch, legacy, targets[t].name, MAX_VARIABLES, "\tucomisd", NULL, true);
        expect(arch, legacy, targets[t].name, RELU_FLOAT, "\tmaxss", NULL, false);
        expect(arch, legacy, targets[t].name, MASK_GREATER, "\tcmpsd", NULL, false);
        expect(arch, legacy, targets[t].name, MASK_GREATER, "\tucomisd", NULL, true);
        expect(arch, legacy, targets[t].name, ORDERED, "\tcmpsd $", NULL, true);
        expect(arch, legacy, targets[t].name, ORDERED, "\tucomisd", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, MAX_VARIABLES, "\tvmaxsd", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, MAX_VARIABLES, "\tvcmpsd $30", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, RELU_FLOAT, "\tvcmpss $30", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, MASK_GREATER, "\tvcmpsd $30", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, MASK_GREATER, "\tvblendvpd", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, MIN_LT_BOUND_FLOAT, "\tvcmpss $17", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, targets[t].name, APART, "\tvcmpsd $12", NULL, true);
    }
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MASK_GREATER, "\txscmpgtdp", NULL, false);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MASK_GREATER, "\tfcmpu", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MAX_VARIABLES, "\txxsel", NULL, false);
    /* xsmaxcdp raises the invalid exception on a signaling NaN only. */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MAX_GE_BOUND, "\txsmaxcdp", NULL, true);
}

static void test_x86(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *name;
    } targets[] = {
        {ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64"},
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 pentium4"},
    };
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        anvil_arch_t arch = targets[t].arch;
        anvil_cpu_model_t cpu = targets[t].cpu;
        const char *name = targets[t].name;
        /* The boolean is tested in its register, or on i386 in its stack slot. */
        const char *boolean_test = arch == ANVIL_ARCH_X86 ? "\tcmpl $0, " : "\ttestl";
        expect(arch, cpu, name, MAX_VARIABLES, "\tmaxsd", NULL, true);
        expect(arch, cpu, name, MAX_VARIABLES, "\tucomisd", NULL, false);
        expect(arch, cpu, name, MIN_FLIPPED, "\tminsd", NULL, true);
        expect(arch, cpu, name, MAX_GE_BOUND, "\tmaxsd", NULL, true);
        /* One compare (of the condition or of its inverse, whichever arm the destination holds) and the mask. */
        expect(arch, cpu, name, MAX_GE, "\tcmpsd", NULL, true);
        expect(arch, cpu, name, MAX_GE, "\tmaxsd", NULL, false);
        expect(arch, cpu, name, NOT_LE, "\tcmpsd", NULL, true);
        expect(arch, cpu, name, NOT_LE, "\tmaxsd", NULL, false);
        expect(arch, cpu, name, RELU_FLOAT, "\tmaxss", NULL, true);
        expect(arch, cpu, name, MAX_TWO_ZEROS, "\tmaxsd", NULL, true);
        expect(arch, cpu, name, MASK_GREATER, "\tcmpsd", NULL, true);
        expect(arch, cpu, name, MASK_GREATER, "\tandnps", NULL, true);
        expect(arch, cpu, name, MASK_GREATER, "\torps", NULL, true);
        expect(arch, cpu, name, MASK_GREATER, "\tucomisd", NULL, false);
        /* LT or GT is two codes: the flags of ucomisd and a branch around a copy. */
        expect(arch, cpu, name, APART, "\tucomisd", NULL, true);
        expect(arch, cpu, name, APART, "\tcmpsd", NULL, false);
        expect(arch, cpu, name, APART, "\tmovaps", NULL, true);
        /* ord and uno, each the other's inverse: one cmpsd ($7 or $3) either way. */
        expect(arch, cpu, name, ORDERED, "\tcmpsd", NULL, true);
        expect(arch, cpu, name, ORDERED, "\tucomisd", NULL, false);
        expect(arch, cpu, name, UNORDERED, "\tcmpsd", NULL, true);
        expect(arch, cpu, name, UNORDERED, "\tucomisd", NULL, false);
        /* Without branch weights, an arm computed for the select alone keeps the branch. */
        expect(arch, cpu, name, SPECULATED, "\tucomisd", NULL, true);
        expect(arch, cpu, name, SPECULATED, "\tcmpsd", NULL, false);
        expect(arch, cpu, name, BOOLEAN, boolean_test, NULL, true);
        expect(arch, cpu, name, BOOLEAN, "\tmovaps", NULL, true);
        /* A constant arm of a select by a boolean: the lowering's branch
         * builds it on its own path (fp_compare_select_classes), not the
         * MachineIR select's branch around a copy. */
        expect(arch, cpu, name, BOOLEAN, ".Lf_skip_", NULL, true);
        expect(arch, cpu, name, BOOLEAN_CONSTANT, ".Lf_skip_", NULL, false);
        expect(arch, cpu, name, BOOLEAN_CONSTANT, ".L.1f_entry_select_", NULL, true);
        expect_constant_after_branch(arch, cpu, name);
        /* A vector chosen by a boolean: a branch around one copy of all 128 bits. */
        expect(arch, cpu, name, VECTOR_BOOLEAN, boolean_test, NULL, true);
        expect(arch, cpu, name, VECTOR_BOOLEAN, "\tmovaps", NULL, true);
        expect(arch, cpu, name, VECTOR_BOOLEAN, "\tcmpps", NULL, false);
    }
    /* System V: a in XMM0, b in XMM1, the result in XMM0.  The maximum
     * keeps a as its destination; the minimum b < a ? b : a is b's, through
     * the temporary XMM15 since the result is a's register; the mask of
     * b < a chooses c (the destination's copy of it) where set. */
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64", MAX_VARIABLES, "\tmaxsd %xmm1, %xmm0", NULL, true);
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64", MIN_FLIPPED, "\tminsd %xmm0, %xmm15", NULL, true);
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64", MIN_FLIPPED, "\tmovaps %xmm15, %xmm0", NULL, true);
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64", MASK_GREATER, "\tcmpsd $1, %xmm0, %xmm15", NULL, true);
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64", MASK_GREATER, "\tandnps %xmm3, %xmm15", NULL, true);
    /* Windows x64: the temporary is XMM5. */
    win64 = true;
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64 win64", MIN_FLIPPED, "\tminsd %xmm0, %xmm5", NULL, true);
    expect(ANVIL_ARCH_X86_64, ANVIL_CPU_GENERIC, "x86-64 win64", MASK_GREATER, "\tcmpsd $1, %xmm0, %xmm5", NULL, true);
    win64 = false;
    /* i386 allocates XMM4 too (a product's destination: the temporary
     * serves no multiplication); the instructions whose printing writes it
     * declare it as scratch. */
    expect(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 pentium4", EIGHT_LIVE, "\tmulsd", "%xmm4", true);
    /* The select keeps its operands out of XMM4, not the compare's: a mask
     * whose compare reads XMM4 branches instead of overwriting it (with
     * the operand pinned there: x86_mir_lowering_regression). */
    expect(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "i386 pentium4", MASK_EIGHT_LIVE, "\tcmpsd", ", %xmm4, %xmm4", false);
    /* AVX: the VEX forms only.  A bound is three-operand, so it needs no
     * temporary; a mask is a compare and a blend, shorter than the branch,
     * so it is taken where the legacy rule keeps the branch; every
     * predicate is one compare. */
    for (int i386 = 0; i386 < 2; i386++) {
        anvil_arch_t arch = i386 ? ANVIL_ARCH_X86 : ANVIL_ARCH_X86_64;
        const char *name = i386 ? "i386 haswell" : "x86-64 haswell";
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MAX_VARIABLES, "\tvmaxsd", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MAX_VARIABLES, "\tmaxsd", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MIN_FLIPPED, "\tvminsd", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MIN_FLIPPED, "\tvmovaps", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MASK_GREATER, "\tvcmpsd", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MASK_GREATER, "\tvblendvpd", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MASK_GREATER, "\tandnps", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, MASK_GREATER, "\tcmpsd", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, SPECULATED, "\tvblendvpd", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, SPECULATED, "\tvucomisd", NULL, false);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, APART, "\tvcmpsd $12", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, RELU_FLOAT, "\tvmaxss", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, VECTOR_BOOLEAN, "\tvmovaps", NULL, true);
        expect(arch, ANVIL_CPU_X86_64_HASWELL, name, VECTOR_BOOLEAN, "\tmovaps", NULL, false);
    }
    /* The x87 FPU: no maximum, no mask, selects branch. */
    expect(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "i386 i486", MAX_VARIABLES, "\tmaxsd", NULL, false);
    expect(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "i386 i486", MASK_GREATER, "\tcmpsd", NULL, false);
    expect(ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "i386 i486", BOOLEAN, NULL, NULL, true);
}

/* compile_loop on i386 (Pentium 4): each copy's bounds print maxsd and
 * minsd, the zero rematerialized for the compare and for the select being
 * one value (anvil_mir_fp_select); and as a bound declares no temporary
 * (x86_annotate_printer_registers), the copies keep the accumulators in
 * registers, stored once each at the end of the unrolled body. */
static void test_unrolled_bounds(void)
{
    char *assembly = compile_loop(ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4);
    const char *body = assembly ? find_block_label(assembly, "f", "unroll.body") : NULL;
    const char *rest = assembly ? find_block_label(assembly, "f", "unroll.rest") : NULL;
    size_t stores = SIZE_MAX;
    if (body && rest && rest > body) {
        char *copies = malloc((size_t)(rest - body) + 1);
        if (copies) {
            memcpy(copies, body, (size_t)(rest - body));
            copies[rest - body] = '\0';
            stores = count_lines(copies, "\tmovsd %xmm", "(%esp)");
            free(copies);
        }
    }
    CHECK(assembly && count_lines(assembly, "\tmaxsd", NULL) > 1 && !has_line(assembly, "\tcmpsd", NULL), "i386: the unrolled copies' bounds print maxsd");
    CHECK(stores <= 3, "i386: the unrolled copies keep their accumulators in registers");
    if (assembly && (stores > 3 || has_line(assembly, "\tcmpsd", NULL)))
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
}

static void test_other_targets(void)
{
    for (shape_t shape = MAX_VARIABLES; shape <= MAX_TWO_ZEROS; shape++) {
        if (shape == VECTOR_BOOLEAN)
            continue;
        expect(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, "arm64", shape, shape == EIGHT_LIVE ? NULL : "\tfcsel", NULL, true);
        expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", shape, NULL, NULL, true);
        expect(ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, "ppc64", shape, NULL, NULL, true);
        expect(ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, "ppc32", shape, NULL, NULL, true);
        expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, "zarch z13", shape, NULL, NULL, true);
        expect(ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, "s390", shape, NULL, NULL, true);
        expect(ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, "s370", shape, NULL, NULL, true);
    }
    /* PowerPC and SystemZ too branch in the lowering for a constant arm of
     * a select by a boolean, around a copy in MachineIR otherwise. */
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *name, *select_label, *holding;
    } branching[] = {
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", ".Lf_select_done_", NULL},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_GENERIC, "ppc64", ".Lf_select_done_", NULL},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_GENERIC, "ppc32", ".Lf_select_done_", NULL},
        {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, "zarch z13", "F#SEL_", NULL},
        {ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, "s390", "F#SEL_", NULL},
        /* Assembler XF: a numbered label, its text beside it. */
        {ANVIL_ARCH_S370, ANVIL_CPU_GENERIC, "s370", "#", "F#SEL_"},
    };
    for (size_t t = 0; t < sizeof(branching) / sizeof(branching[0]); t++) {
        expect(branching[t].arch, branching[t].cpu, branching[t].name, BOOLEAN, branching[t].select_label, branching[t].holding, true);
        expect(branching[t].arch, branching[t].cpu, branching[t].name, BOOLEAN_CONSTANT, branching[t].select_label, branching[t].holding, false);
    }
    expect(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, "arm64", BOOLEAN_CONSTANT, "\tfmov", NULL, true);
    /* A whole vector chosen by a boolean branches in the IR lowering, an
     * arm copied on its path where the printer takes vector registers
     * (POWER9's xxlor, the z13's VLR); PowerPC before VSX takes none. */
    expect(ANVIL_ARCH_ARM64, ANVIL_CPU_GENERIC, "arm64", VECTOR_BOOLEAN, NULL, NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", VECTOR_BOOLEAN, "\txxlor", NULL, true);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, "zarch z13", VECTOR_BOOLEAN, "         VLR   V", NULL, true);
    /* z14 (vector enhancements 1): WFMAXDB and WFMINDB in mode 2 by a
     * nonzero constant, as PowerPC, where the FP environment is not read;
     * z13, binary FP on older models and HFP branch. */
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14 accessed", MAX_GE_BOUND, "         WFMAX", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14 accessed", MAX_GE_BOUND, "         CDBR", NULL, true);
    fp_unread = true;
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", MAX_GE_BOUND, "         WFMAXDB ", ",2", true);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", MIN_LT_BOUND_FLOAT, "         WFMINSB ", ",2", true);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", MIN_LT_BOUND_FLOAT, "         CEBR", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, "zarch z13", MIN_LT_BOUND_FLOAT, "         WFMIN", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", MAX_GE_BOUND, "         CDBR", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", MAX_VARIABLES, "         WFMAX", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", RELU_FLOAT, "         WFMAX", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14", MAX_GE, "         WFMAX", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z13, "zarch z13", MAX_GE_BOUND, "         WFMAX", NULL, false);
    expect(ANVIL_ARCH_S390, ANVIL_CPU_GENERIC, "s390", MAX_GE_BOUND, "         WFMAX", NULL, false);
    hexadecimal = true;
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14 HFP", MAX_GE_BOUND, "         WFMAX", NULL, false);
    expect(ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, "zarch z14 HFP", MAX_GE_BOUND, "         CDR", NULL, true);
    hexadecimal = false;
    /* xsmaxcdp gives the first operand for two zeros on some implementations: a bound by a nonzero constant only. */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MAX_VARIABLES, "\txsmaxcdp", NULL, false);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MAX_VARIABLES, "\txxsel", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MAX_GE_BOUND, "\txsmaxcdp", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", MIN_FLIPPED, "\txsmincdp", NULL, false);
    fp_unread = false;
}

int main(void)
{
    /* The select forms of a function that does not read the FP
     * environment (MCC's default, as clang's), then those of one that
     * does. */
    fp_unread = true;
    test_unrolled_bounds();
    test_x86();
    fp_unread = false;
    test_quiet_compares();
    test_same_arms();
    test_other_targets();
    if (failures) {
        fprintf(stderr, "fp_select_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("fp_select_regression: all passed\n");
    return 0;
}
