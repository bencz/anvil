/* PowerPC instruction forms chosen by the CPU's features, on ppc32, ppc64
 * and ppc64le, each checked on a CPU that has the feature and on one that
 * lacks it: direct moves between general and floating-point registers
 * (POWER8), FP constants (xxlxor, xxspltidp and xxsplti32dx on POWER10,
 * else a literal pool load, PC-relative plfd with ISA 3.1), mod and extswsli
 * (POWER9), branch-free FP selects (xscmp*dp with xxsel on POWER9, fsel
 * with the graphics group), 0/1 from a condition (setbc on POWER10, isel,
 * mfocrf, mfcr), prefixed immediates and displacements (POWER10, counted
 * at their largest size by branch reach), the .machine directive and
 * PC-relative ELFv2 code (POWER10 on ppc64le: no TOC pointer). */
#include "anvil/anvil.h"
#include "anvil/anvil_opt.h"
#include "asm_text.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;
/* Features compile() takes away from the CPU model. */
static anvil_cpu_features_t disabled_features = 0;
/* The relocation model compile() selects. */
static anvil_reloc_model_t reloc_model = ANVIL_RELOC_DEFAULT;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "[FAIL] %s\n", msg); \
        failures++; \
    } \
} while (0)

typedef enum {
    INT_TO_DOUBLE,     /* (double)i32 */
    DOUBLE_TO_INT,     /* (i32)double */
    DOUBLE_TO_STORED,  /* counter = (i32)double, returning 0 */
    DOUBLE_TO_UNSIGNED, /* (u32)double */
    LONG_TO_DOUBLE,    /* bits of an i64 as a double */
    DOUBLE_TO_LONG,    /* bits of a double as an i64 */
    WORD_TO_FLOAT,     /* bits of an i32 as a float */
    FLOAT_TO_WORD,     /* bits of a float as an i32 */
    ZERO_DOUBLE,       /* 0.0 */
    SPLAT_DOUBLE,      /* 1.5, a single */
    WORDS_DOUBLE,      /* 0.1 */
    DENORMAL_FLOAT,    /* 1e-40f, a denormal single */
    SIGNED_MOD,        /* i32 % i32 */
    UNSIGNED_MOD,      /* u64 % u64 */
    SCALED_INDEX,      /* sext(a + b) << 3 */
    WIDE_CONSTANT,     /* 0x123456789abcdef */
    WIDE_ADD,          /* i32 + 100000 */
    FAR_LOAD,          /* *(i32 *)(p + 400000) */
    LESS,              /* zext(a < b) */
    SELECT_GREATER,    /* a > b ? c : d (double) */
    SELECT_NOT_LESS,   /* !(a < b) ? c : d (double), unordered */
    SELECT_NONNEGATIVE, /* a >= 0.0 ? c : d */
    BOUND_MAX,          /* a > 2.5 ? a : 2.5 */
    BOUND_MIN,          /* a > 2.5 ? 2.5 : a */
    BOUND_UNORDERED,    /* !(a <= 2.5) ? a : 2.5 */
    BOUND_ZERO,         /* a > 0.0 ? a : 0.0 */
    BOUND_VARIABLE,     /* a > b ? a : b */
    BOUND_NAN_MAX,      /* a > NaN ? a : NaN, always NaN */
    BOUND_NAN_MIN,      /* a > NaN ? NaN : a, always a */
    CARRY_ADD,          /* b + (a + 100000 u< a) (i64): the add's carry */
    GLOBAL_LOAD,        /* counter = counter + 1, returning the old value, no call */
    GLOBAL_ADDRESS,     /* &counter */
    GLOBAL_FIELDS,      /* *(i64 *)(bytes + 14) = *(i64 *)(bytes + 6), returning it */
    EXTERN_FIELD,       /* ext[1] of an i64 array another module defines */
    GLOBAL_ESCAPES,     /* counter = counter + 1; return &counter */
    GLOBAL_SWAPPED,     /* old = bswap(counter); counter = bswap(a); return old (a byte-reversed load and store) */
    NOT_LESS,           /* a >= b, as 0 or 1 */
    FP_APART,           /* a < b or a > b (double, ordered), as 0 or 1: two CR0 bits */
    SELECT_APART,       /* a < b or a > b ? c : d (double) */
    FLOAT_CONSTANT,     /* 0.1f */
    BIG_FRAME,          /* int local[10000] passed to use(), returning local[9000] */
    SIBLING             /* return s(a + 1), s a recursive function of the module */
} shape_t;

static anvil_value_t *param(anvil_func_t *func, size_t index)
{
    return anvil_func_get_param(func, index);
}

/* Functions that do not read the FP environment (accessed by default). */
static bool fp_unread = false;

static char *compile(anvil_arch_t arch, anvil_cpu_model_t cpu, shape_t shape)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (ctx)
        anvil_ctx_set_fp_environment_access(ctx, !fp_unread);
    if (!ctx || anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK || (disabled_features && anvil_ctx_disable_feature(ctx, disabled_features) != ANVIL_OK) ||
        anvil_ctx_set_reloc_model(ctx, reloc_model) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "forms");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *u64 = anvil_type_u64(ctx);
    anvil_type_t *f32 = anvil_type_f32(ctx), *f64 = anvil_type_f64(ctx), *i8 = anvil_type_i8(ctx);
    anvil_type_t *bytes = anvil_type_ptr(ctx, i8);
    anvil_type_t *result = i32, *params[4] = {i32, i32, i32, i32};
    size_t count = 0;
    switch (shape) {
    case INT_TO_DOUBLE:
        result = f64, count = 1;
        break;
    case DOUBLE_TO_STORED:
        params[0] = f64, count = 1;
        break;
    case DOUBLE_TO_INT:
    case DOUBLE_TO_LONG:
    case DOUBLE_TO_UNSIGNED:
        result = shape == DOUBLE_TO_LONG ? i64 : shape == DOUBLE_TO_INT ? i32 : anvil_type_u32(ctx), params[0] = f64, count = 1;
        break;
    case LONG_TO_DOUBLE:
        result = f64, params[0] = i64, count = 1;
        break;
    case WORD_TO_FLOAT:
        result = f32, count = 1;
        break;
    case FLOAT_TO_WORD:
        params[0] = f32, count = 1;
        break;
    case ZERO_DOUBLE:
    case SPLAT_DOUBLE:
    case WORDS_DOUBLE:
        result = f64;
        break;
    case DENORMAL_FLOAT:
        result = f32;
        break;
    case SIGNED_MOD:
        count = 2;
        break;
    case UNSIGNED_MOD:
        result = params[0] = params[1] = u64, count = 2;
        break;
    case SCALED_INDEX:
        result = i64, count = 2;
        break;
    case WIDE_CONSTANT:
        result = i64;
        break;
    case WIDE_ADD:
        count = 1;
        break;
    case FAR_LOAD:
        params[0] = bytes, count = 1;
        break;
    case LESS:
    case NOT_LESS:
        count = 2;
        break;
    case FLOAT_CONSTANT:
        result = f32;
        break;
    case SIBLING:
        count = 1;
        break;
    case BIG_FRAME:
        break;
    case SELECT_GREATER:
    case SELECT_NOT_LESS:
    case SELECT_APART:
        result = params[0] = params[1] = params[2] = params[3] = f64, count = 4;
        break;
    case FP_APART:
        params[0] = params[1] = f64, count = 2;
        break;
    case SELECT_NONNEGATIVE:
        result = params[0] = params[1] = params[2] = f64, count = 3;
        break;
    case BOUND_MAX:
    case BOUND_MIN:
    case BOUND_UNORDERED:
    case BOUND_ZERO:
    case BOUND_VARIABLE:
    case BOUND_NAN_MAX:
    case BOUND_NAN_MIN:
        result = params[0] = params[1] = f64, count = 2;
        break;
    case CARRY_ADD:
        result = params[0] = params[1] = u64, count = 2;
        break;
    case GLOBAL_LOAD:
        break;
    case GLOBAL_SWAPPED:
        count = 1;
        break;
    case GLOBAL_ADDRESS:
    case GLOBAL_ESCAPES:
        result = anvil_type_ptr(ctx, i32);
        break;
    case GLOBAL_FIELDS:
    case EXTERN_FIELD:
        result = i64;
        break;
    }
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, params, count, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *value = NULL;
    switch (shape) {
    case INT_TO_DOUBLE:
        value = anvil_build_sitofp(ctx, param(func, 0), f64, "value");
        break;
    case DOUBLE_TO_INT:
        value = anvil_build_fptosi(ctx, param(func, 0), i32, "value");
        break;
    case DOUBLE_TO_STORED: {
        anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL);
        anvil_build_store(ctx, anvil_build_fptosi(ctx, param(func, 0), i32, "converted"), counter);
        value = anvil_const_i32(ctx, 0);
        break;
    }
    case DOUBLE_TO_UNSIGNED:
        value = anvil_build_fptoui(ctx, param(func, 0), result, "value");
        break;
    case LONG_TO_DOUBLE:
    case DOUBLE_TO_LONG:
    case WORD_TO_FLOAT:
    case FLOAT_TO_WORD:
        value = anvil_build_bitcast(ctx, param(func, 0), result, "value");
        break;
    case ZERO_DOUBLE:
        value = anvil_const_f64(ctx, 0.0);
        break;
    case SPLAT_DOUBLE:
        value = anvil_const_f64(ctx, 1.5);
        break;
    case WORDS_DOUBLE:
        value = anvil_const_f64(ctx, 0.1);
        break;
    case DENORMAL_FLOAT:
        value = anvil_const_f32(ctx, 1e-40f);
        break;
    case SIGNED_MOD:
        value = anvil_build_smod(ctx, param(func, 0), param(func, 1), "value");
        break;
    case UNSIGNED_MOD:
        value = anvil_build_umod(ctx, param(func, 0), param(func, 1), "value");
        break;
    case SCALED_INDEX:
        value = anvil_build_sext(ctx, anvil_build_add(ctx, param(func, 0), param(func, 1), "sum"), i64, "wide");
        value = anvil_build_shl(ctx, value, anvil_const_i64(ctx, 3), "value");
        break;
    case WIDE_CONSTANT:
        value = anvil_const_i64(ctx, 0x123456789abcdefLL);
        break;
    case WIDE_ADD:
        value = anvil_build_add(ctx, param(func, 0), anvil_const_i32(ctx, 100000), "value");
        break;
    case FAR_LOAD: {
        anvil_value_t *indices[] = {anvil_const_i64(ctx, 400000)};
        anvil_value_t *far = anvil_build_gep(ctx, i8, param(func, 0), indices, 1, "far");
        value = anvil_build_load(ctx, i32, anvil_build_bitcast(ctx, far, anvil_type_ptr(ctx, i32), "word"), "value");
        break;
    }
    case LESS:
        value = anvil_build_zext(ctx, anvil_build_cmp_lt(ctx, param(func, 0), param(func, 1), "less"), i32, "value");
        break;
    case SELECT_GREATER:
    case SELECT_NOT_LESS:
    case SELECT_APART: {
        anvil_fcmp_pred_t pred = shape == SELECT_GREATER ? ANVIL_FCMP_OGT : shape == SELECT_APART ? ANVIL_FCMP_ONE : ANVIL_FCMP_UGE;
        anvil_value_t *test = anvil_build_fcmp(ctx, pred, param(func, 0), param(func, 1), "test");
        value = anvil_build_select(ctx, test, param(func, 2), param(func, 3), "value");
        break;
    }
    case SELECT_NONNEGATIVE: {
        anvil_value_t *test = anvil_build_fcmp(ctx, ANVIL_FCMP_OGE, param(func, 0), anvil_const_f64(ctx, 0.0), "test");
        value = anvil_build_select(ctx, test, param(func, 1), param(func, 2), "value");
        break;
    }
    case BOUND_MAX:
    case BOUND_MIN:
    case BOUND_UNORDERED:
    case BOUND_ZERO:
    case BOUND_VARIABLE:
    case BOUND_NAN_MAX:
    case BOUND_NAN_MIN: {
        bool nan_bound = shape == BOUND_NAN_MAX || shape == BOUND_NAN_MIN;
        anvil_value_t *bound = shape == BOUND_VARIABLE ? param(func, 1) : anvil_const_f64(ctx, nan_bound ? NAN : shape == BOUND_ZERO ? 0.0 : 2.5);
        anvil_fcmp_pred_t pred = shape == BOUND_UNORDERED ? ANVIL_FCMP_UGT : ANVIL_FCMP_OGT;
        anvil_value_t *test = anvil_build_fcmp(ctx, pred, param(func, 0), bound, "test");
        value = shape == BOUND_MIN || shape == BOUND_NAN_MIN ? anvil_build_select(ctx, test, bound, param(func, 0), "value")
                                   : anvil_build_select(ctx, test, param(func, 0), bound, "value");
        break;
    }
    case CARRY_ADD: {
        anvil_value_t *sum = anvil_build_add(ctx, param(func, 0), anvil_const_u64(ctx, 100000), "sum");
        anvil_value_t *carry = anvil_build_zext(ctx, anvil_build_cmp_ult(ctx, sum, param(func, 0), "wrapped"), u64, "carry");
        value = anvil_build_add(ctx, param(func, 1), carry, "value");
        break;
    }
    case GLOBAL_LOAD: {
        anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL);
        value = anvil_build_load(ctx, i32, counter, "value");
        anvil_build_store(ctx, anvil_build_add(ctx, value, anvil_const_i32(ctx, 1), "next"), counter);
        break;
    }
    case GLOBAL_ADDRESS:
        value = anvil_const_symbol_addr(anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL));
        break;
    case GLOBAL_FIELDS: {
        anvil_type_t *array = anvil_type_array(ctx, i8, 32);
        anvil_value_t *base = anvil_const_symbol_addr(anvil_module_add_global(module, "bytes", array, ANVIL_LINK_INTERNAL));
        anvil_value_t *from[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 6)}, *to[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 14)};
        anvil_type_t *wide = anvil_type_ptr(ctx, i64);
        value = anvil_build_load(ctx, i64, anvil_const_ptr_cast(anvil_const_gep(base, array, from, 2), wide), "value");
        anvil_build_store(ctx, value, anvil_const_ptr_cast(anvil_const_gep(base, array, to, 2), wide));
        break;
    }
    case EXTERN_FIELD: {
        anvil_type_t *array = anvil_type_array(ctx, i64, 4);
        anvil_value_t *index[] = {anvil_const_i32(ctx, 0), anvil_const_i32(ctx, 1)};
        anvil_value_t *base = anvil_const_symbol_addr(anvil_module_declare_global(module, "ext", array, ANVIL_LINK_EXTERNAL));
        value = anvil_build_load(ctx, i64, anvil_const_gep(base, array, index, 2), "value");
        break;
    }
    case GLOBAL_SWAPPED: {
        anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL);
        value = anvil_build_bswap(ctx, anvil_build_load(ctx, i32, counter, "stored"), "value");
        anvil_build_store(ctx, anvil_build_bswap(ctx, param(func, 0), "swapped"), counter);
        break;
    }
    case NOT_LESS:
        value = anvil_build_zext(ctx, anvil_build_cmp_ge(ctx, param(func, 0), param(func, 1), "not_less"), i32, "value");
        break;
    case FP_APART:
        value = anvil_build_zext(ctx, anvil_build_fcmp(ctx, ANVIL_FCMP_ONE, param(func, 0), param(func, 1), "apart"), i32, "value");
        break;
    case FLOAT_CONSTANT:
        value = anvil_const_f32(ctx, 0.1f);
        break;
    case SIBLING: {
        anvil_func_t *callee = anvil_func_create(module, "s", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_INTERNAL);
        anvil_block_t *more = anvil_block_create(callee, "more"), *done = anvil_block_create(callee, "done");
        anvil_set_insert_point(ctx, anvil_func_get_entry(callee));
        anvil_value_t *x = param(callee, 0);
        anvil_build_br_cond(ctx, anvil_build_cmp_le(ctx, x, anvil_const_i32(ctx, 0), "last"), done, more);
        anvil_set_insert_point(ctx, done);
        anvil_build_ret(ctx, anvil_const_i32(ctx, 0));
        anvil_set_insert_point(ctx, more);
        anvil_value_t *inner[] = {anvil_build_sub(ctx, x, anvil_const_i32(ctx, 1), "less")};
        anvil_value_t *rest = NULL;
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), inner, 1, "rest", &rest);
        /* A difference: no accumulator turns s into a loop, so it keeps
         * calling itself and is not inlined into f. */
        anvil_build_ret(ctx, anvil_build_sub(ctx, rest, x, "difference"));
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_value_t *outer[] = {anvil_build_add(ctx, param(func, 0), anvil_const_i32(ctx, 1), "next")};
        anvil_build_call_checked(ctx, anvil_func_get_value(callee), outer, 1, "value", &value);
        break;
    }
    case BIG_FRAME: {
        anvil_type_t *array = anvil_type_array(ctx, i32, 10000);
        anvil_type_t *one[] = {anvil_type_ptr(ctx, i32)};
        anvil_func_t *use = anvil_func_declare(module, "use", anvil_type_func(ctx, anvil_type_void(ctx), one, 1, false));
        anvil_value_t *local = anvil_build_alloca(ctx, array, "local");
        anvil_value_t *base = anvil_build_bitcast(ctx, local, one[0], "base");
        anvil_value_t *args[] = {base};
        anvil_build_call_checked(ctx, anvil_func_get_value(use), args, 1, "", NULL);
        anvil_value_t *indices[] = {anvil_const_i64(ctx, 9000)};
        value = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, base, indices, 1, "element"), "value");
        break;
    }
    case GLOBAL_ESCAPES: {
        anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL);
        anvil_value_t *old = anvil_build_load(ctx, i32, counter, "old");
        anvil_build_store(ctx, anvil_build_add(ctx, old, anvil_const_i32(ctx, 1), "next"), counter);
        value = anvil_const_symbol_addr(counter);
        break;
    }
    }
    anvil_build_ret(ctx, value);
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

static const char *arch_name(anvil_arch_t arch)
{
    return arch == ANVIL_ARCH_PPC32 ? "ppc32" : arch == ANVIL_ARCH_PPC64 ? "ppc64" : "ppc64le";
}

/* `shape` on `arch` and `cpu` prints a line starting with `start` (and
 * holding `holding`), or none when `present` is false. */
static void expect(anvil_arch_t arch, anvil_cpu_model_t cpu, const char *cpu_name, shape_t shape, const char *what, const char *start,
                   const char *holding, bool present)
{
    char *assembly = compile(arch, cpu, shape);
    bool valid = assembly && has_line(assembly, start, holding) == present;
    char message[200];
    snprintf(message, sizeof(message), "%s %s: %s %s %s", arch_name(arch), cpu_name, what, present ? "prints" : "does not print", start + 1);
    CHECK(valid, message);
    if (!valid && assembly)
        fprintf(stderr, "%s\n", assembly);
    free(assembly);
}

static const anvil_arch_t arches[] = {ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64, ANVIL_ARCH_PPC64LE};

static void test_direct_moves(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_arch_t arch = arches[a];
        bool wide = arch != ANVIL_ARCH_PPC32;
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", INT_TO_DOUBLE, "int to double", "\tmtfprwa", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", INT_TO_DOUBLE, "int to double", "\tmtfprwa", NULL, false);
        /* fcfid reads a doubleword: a 32-bit ABI stores the word and its
         * sign apart. */
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", INT_TO_DOUBLE, "int to double", "\tsrawi %r0", ", 31", !wide);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", DOUBLE_TO_INT, "double to int", "\tmffprwz", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", DOUBLE_TO_INT, "double to int", "\tmffprwz", NULL, false);
        /* A word stored is never sign-extended first, moved or loaded from the scratch slot. */
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", DOUBLE_TO_STORED, "a stored double to int", "\tmffprwz", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", DOUBLE_TO_STORED, "a stored double to int", "\textsw", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", DOUBLE_TO_STORED, "a stored double to int", "\tlwz", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", DOUBLE_TO_STORED, "a stored double to int", "\tlwa", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", WORD_TO_FLOAT, "word bits as a float", "\txscvspdpn", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", WORD_TO_FLOAT, "word bits as a float", "\tmtvsrws", NULL, true);
        /* Before POWER9 the word goes to word 0 by mtvsrwz and a shift. */
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", WORD_TO_FLOAT, "word bits as a float", "\tmtvsrws", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", WORD_TO_FLOAT, "word bits as a float", "\tmtvsrwz", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", WORD_TO_FLOAT, "word bits as a float", "\txxsldwi", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", FLOAT_TO_WORD, "float bits as a word", "\txscvdpspn", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", FLOAT_TO_WORD, "float bits as a word", "\txscvdpspn", NULL, false);
        /* The shared pair lowering takes no bit cast between a register
         * pair and a double. */
        if (!wide)
            continue;
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", LONG_TO_DOUBLE, "doubleword bits as a double", "\tmtfprd", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", DOUBLE_TO_LONG, "double bits as a doubleword", "\tmffprd", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", DOUBLE_TO_LONG, "double bits as a doubleword", "\tmffprd", NULL, false);
    }
}

static void test_fp_constants(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_arch_t arch = arches[a];
        expect(arch, ANVIL_CPU_PPC64_POWER7, "power7", ZERO_DOUBLE, "0.0", "\txxlxor", NULL, true);
        if (arch == ANVIL_ARCH_PPC32)
            expect(arch, ANVIL_CPU_PPC_G4E, "7450", ZERO_DOUBLE, "0.0", "\txxlxor", NULL, false);
        else
            expect(arch, ANVIL_CPU_PPC64_970, "970", ZERO_DOUBLE, "0.0", "\txxlxor", NULL, false);
        /* The splats are prefixed instructions, which the 32-bit ABI never uses: its constants come from the pool. */
        bool wide = arch != ANVIL_ARCH_PPC32;
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", SPLAT_DOUBLE, "1.5", "\txxspltidp", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SPLAT_DOUBLE, "1.5", "\txxspltidp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WORDS_DOUBLE, "0.1", "\txxsplti32dx", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WORDS_DOUBLE, "0.1", "\txxspltidp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WORDS_DOUBLE, "0.1", "\tlfd", "(%r11)", !wide);
        /* xxspltidp leaves a denormal single immediate undefined. */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", DENORMAL_FLOAT, "a denormal float", "\txxspltidp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", DENORMAL_FLOAT, "a denormal float", "\txxsplti32dx", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", WORDS_DOUBLE, "0.1", "\tlfd", "(%r11)", true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", WORDS_DOUBLE, "0.1", "\tstw", NULL, false);
        /* ISA 3.1 without its vector splats: the pool, PC-relative where the ABI is. */
        disabled_features = ANVIL_FEATURE_PPC_POWER10_VEC;
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10 without its vector unit", WORDS_DOUBLE, "0.1", "\tplfd", "@pcrel", arch == ANVIL_ARCH_PPC64LE);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10 without its vector unit", WORDS_DOUBLE, "0.1", "\tlfd", "(%r11)", arch != ANVIL_ARCH_PPC64LE);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10 without its vector unit", FLOAT_CONSTANT, "0.1f", "\tplfs", "@pcrel", arch == ANVIL_ARCH_PPC64LE);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10 without its vector unit", FLOAT_CONSTANT, "0.1f", "\tlfs", "(%r11)", arch != ANVIL_ARCH_PPC64LE);
        disabled_features = 0;
    }
}

static void test_fixed_point(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_arch_t arch = arches[a];
        bool wide = arch != ANVIL_ARCH_PPC32;
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SIGNED_MOD, "a signed remainder", "\tmodsw", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SIGNED_MOD, "a signed remainder", "\tmodsw", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", UNSIGNED_MOD, "an unsigned doubleword remainder", "\tmodud", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SCALED_INDEX, "a scaled sign extension", "\textswsli", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SCALED_INDEX, "a scaled sign extension", "\textswsli", NULL, false);
        /* The 32-bit ABI uses no prefixed instruction (ppc_abi_ops_t.unusable_features). */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WIDE_CONSTANT, "a doubleword constant", "\tpli", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", WIDE_CONSTANT, "a doubleword constant", "\tpli", NULL, false);
        /* Beyond 34 bits: pli of the high word, sldi 32, paddi of the low word. */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WIDE_CONSTANT, "a doubleword constant", "\tpli", "19088743", wide);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WIDE_CONSTANT, "a doubleword constant", "\tsldi", ", 32", wide);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WIDE_CONSTANT, "a doubleword constant", "\tpaddi", "2309737967", wide);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", WIDE_ADD, "an add of 100000", "\tpaddi", NULL, wide);
        /* A frame slot beyond 16 bits of displacement. */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", BIG_FRAME, "a far frame slot", "\tplwa", "(%r1)", wide);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BIG_FRAME, "a far frame slot", "\tp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", WIDE_ADD, "an add of 100000", "\tpaddi", NULL, false);
        /* addic, which leaves the carry, takes 16 bits only. */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", CARRY_ADD, "a carried add of 100000", "\taddic", "100000", false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", CARRY_ADD, "a carried add of 100000", "\taddic", "100000", false);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", FAR_LOAD, "a load 400000 bytes on", "\tplwa", "400000(", wide);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", FAR_LOAD, "a load 400000 bytes on", "\tp", NULL, wide);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", FAR_LOAD, "a load 400000 bytes on", "\tp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", LESS, "a < b", "\tsetbc", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", LESS, "a < b", "\tisel", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", LESS, "a < b", "\tsetbc", NULL, false);
        /* a >= b is a < b negated: setbcr, isel with the arms swapped, or the bit flipped by xori. */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", NOT_LESS, "a >= b", "\tsetbcr", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", NOT_LESS, "a >= b", "\tisel", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", NOT_LESS, "a >= b", "\tsetbcr", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER6, "power6", NOT_LESS, "a >= b", "\txori", ", 1", true);
        expect(arch, ANVIL_CPU_PPC64_POWER6, "power6", LESS, "a < b", "\tmfocrf", "%r0, 128", true);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", LESS, "the CPU", "\t.machine", "power10", true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", LESS, "the CPU", "\t.machine", "power8", true);
        expect(arch, ANVIL_CPU_PPC64_POWER6, "power6", LESS, "the CPU", "\t.machine", NULL, false);
        /* Two CR0 bits ORed into CR5's first (bit 20): its field for mfocrf
         * (0x80 >> 5) and its shift for rlwinm (bit 20 to bit 31). */
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", FP_APART, "a <> b", "\tcror", "20, ", true);
        expect(arch, ANVIL_CPU_PPC64_POWER10, "power10", FP_APART, "a <> b", "\tsetbc", ", 20", true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", FP_APART, "a <> b", "\tisel", ", 20", true);
        expect(arch, ANVIL_CPU_PPC64_POWER6, "power6", FP_APART, "a <> b", "\tmfocrf", "%r0, 4", true);
        expect(arch, ANVIL_CPU_PPC64_POWER6, "power6", FP_APART, "a <> b", "\trlwinm", ", 21, 31, 31", true);
        /* Every 64-bit CPU has isel or mfocrf. */
        if (arch == ANVIL_ARCH_PPC32) {
            expect(arch, ANVIL_CPU_PPC_G4E, "7450", LESS, "a < b", "\tmfcr", NULL, true);
            expect(arch, ANVIL_CPU_PPC_G4E, "7450", FP_APART, "a <> b", "\trlwinm", ", 21, 31, 31", true);
        }
    }
}

static void test_fp_selects(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        anvil_arch_t arch = arches[a];
        /* xscmpgtdp raises the invalid exception on a quiet NaN, which
         * fcmpu does not: the mask only where the FP environment is not
         * read. */
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_GREATER, "a > b ? c : d", "\txscmpgtdp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_GREATER, "a > b ? c : d", "\tfcmpu", NULL, true);
        fp_unread = true;
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_GREATER, "a > b ? c : d", "\txscmpgtdp", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_GREATER, "a > b ? c : d", "\txxsel", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_GREATER, "a > b ? c : d", "\tfcmpu", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SELECT_GREATER, "a > b ? c : d", "\txscmpgtdp", NULL, false);
        /* !(a < b) is b > a's complement: the mask of b > a picks d. */
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_NOT_LESS, "!(a < b) ? c : d", "\txscmpgtdp", "%vs32, %vs2, %vs1", true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_NOT_LESS, "!(a < b) ? c : d", "\txxsel", "%vs1, %vs3, %vs4, %vs32", true);
        fp_unread = false;
        /* fsel raises nothing, where fcmpu raises the invalid exception
         * on a signaling NaN: only where the FP environment is not read. */
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfsel", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfcmpu", NULL, true);
        fp_unread = true;
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfsel", "%f1, %f1, %f2, %f3", true);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfcmpu", NULL, false);
        fp_unread = false;
        /* a <> b is two VSX compares: the select keeps fcmpu, its two bits ORed into CR5, and a branch. */
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_APART, "a <> b ? c : d", "\tfcmpu", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_APART, "a <> b ? c : d", "\tcror", "20, ", true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", SELECT_APART, "a <> b ? c : d", "\txxsel", NULL, false);
        /* A bound by a nonzero constant: one xsmaxcdp or xsmincdp, C's select on NaN; zeros (+0 against -0) and
         * two variables keep the compare and xxsel. */
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_MAX, "a > 2.5 ? a : 2.5", "\txsmaxcdp %vs1, %vs1, ", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_MAX, "a > 2.5 ? a : 2.5", "\txxsel", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_MIN, "a > 2.5 ? 2.5 : a", "\txsmincdp %vs1, ", ", %vs1", true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_MIN, "a > 2.5 ? 2.5 : a", "\txsmincdp %vs1, %vs1, ", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_UNORDERED, "!(a <= 2.5) ? a : 2.5", "\txsmaxcdp %vs1, ", ", %vs1", true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_ZERO, "a > 0 ? a : 0", "\txsmaxcdp", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_VARIABLE, "a > b ? a : b", "\txsmaxcdp", NULL, false);
        /* A NaN bound: a > NaN never holds, and xsmaxcdp a, NaN gives NaN, xsmincdp NaN, a gives a (the second operand). */
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_NAN_MAX, "a > NaN ? a : NaN", "\txsmaxcdp %vs1, %vs1, ", NULL, true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_NAN_MIN, "a > NaN ? NaN : a", "\txsmincdp %vs1, ", ", %vs1", true);
        expect(arch, ANVIL_CPU_PPC64_POWER9, "power9", BOUND_NAN_MIN, "a > NaN ? NaN : a", "\txsmincdp %vs1, %vs1, ", NULL, false);
        expect(arch, ANVIL_CPU_PPC64_POWER8, "power8", BOUND_MAX, "a > 2.5 ? a : 2.5", "\txsmaxcdp", NULL, false);
        /* Every 64-bit CPU has the graphics group. */
        if (arch == ANVIL_ARCH_PPC32) {
            fp_unread = true;
            expect(arch, ANVIL_CPU_PPC_G4E, "7450", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfsel", NULL, true);
            expect(arch, ANVIL_CPU_PPC_601, "601", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfsel", NULL, false);
            fp_unread = false;
            expect(arch, ANVIL_CPU_PPC_G4E, "7450", SELECT_NONNEGATIVE, "a >= 0 ? c : d", "\tfsel", NULL, false);
        }
    }
}

/* x < 0 branches past `calls` calls of work(100000 + k) to a call of
 * work(-1): one prefixed pli (8 bytes, 12 with the nop that keeps it off a
 * 64-byte boundary) and bl each on POWER10, lis, ori and bl before it; a
 * TOC-based 64-bit ABI adds a nop after each bl. */
static char *far_calls(anvil_arch_t arch, anvil_cpu_model_t cpu, int calls)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx || anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "reach");
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_type_t *one[] = {i32};
    anvil_func_t *work = anvil_func_declare(module, "work", anvil_type_func(ctx, void_type, one, 1, false));
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, void_type, one, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *body = anvil_block_create(func, "body"), *out = anvil_block_create(func, "out");
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "negative"), out, body);
    anvil_set_insert_point(ctx, body);
    for (int k = 0; k < calls; k++) {
        anvil_value_t *args[] = {anvil_const_i32(ctx, 100000 + k)};
        anvil_build_call_checked(ctx, anvil_func_get_value(work), args, 1, "", NULL);
    }
    anvil_build_br(ctx, out);
    anvil_set_insert_point(ctx, out);
    anvil_value_t *last[] = {anvil_const_i32(ctx, -1)};
    anvil_build_call_checked(ctx, anvil_func_get_value(work), last, 1, "", NULL);
    anvil_build_ret_void(ctx);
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

/* 1800 calls are at most 28.8 KiB before POWER10, within bc's 32 KiB;
 * 2400 on POWER10 as much as 38.4 KiB, which branch reach must count (two
 * or three lines a call, 28.8 KiB at most at 4 bytes a line). */
static void test_prefixed_reach(void)
{
    for (size_t a = 0; a < sizeof(arches) / sizeof(arches[0]); a++) {
        for (int prefixed = 0; prefixed < 2; prefixed++) {
            int calls = prefixed ? 2400 : 1800;
            char *assembly = far_calls(arches[a], prefixed ? ANVIL_CPU_PPC64_POWER10 : ANVIL_CPU_PPC64_POWER9, calls);
            /* The 32-bit ABI keeps lis and ori on POWER10 too, 28.8 KiB at most. */
            bool counted = prefixed && arches[a] != ANVIL_ARCH_PPC32;
            bool valid = assembly && (strstr(assembly, "\tpli %r3, 100000\n") != NULL) == counted && (strstr(assembly, "_reach_") != NULL) == counted;
            char message[160];
            snprintf(message, sizeof(message), "%s %s: a branch past %d calls %s", arch_name(arches[a]), prefixed ? "power10" : "power9", calls,
                     counted ? "counts each pli at 12 bytes and prints over a b" : "reaches");
            CHECK(valid, message);
            free(assembly);
        }
    }
}

/* f(g): work(counter); g(counter), with `counter` a global, `work` a
 * declared function and g a function pointer. */
static char *calls(anvil_arch_t arch, anvil_cpu_model_t cpu)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    if (!ctx || anvil_ctx_set_cpu(ctx, cpu) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        return NULL;
    }
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *module = anvil_module_create(ctx, "calls");
    anvil_type_t *i32 = anvil_type_i32(ctx), *void_type = anvil_type_void(ctx);
    anvil_type_t *one[] = {i32};
    anvil_type_t *work_type = anvil_type_func(ctx, void_type, one, 1, false);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, work_type)};
    anvil_func_t *work = anvil_func_declare(module, "work", work_type);
    anvil_value_t *counter = anvil_module_add_global(module, "counter", i32, ANVIL_LINK_INTERNAL);
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, void_type, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *args[] = {anvil_build_load(ctx, i32, counter, "value")};
    anvil_build_call_checked(ctx, anvil_func_get_value(work), args, 1, "", NULL);
    anvil_build_call_checked(ctx, anvil_func_get_param(func, 0), args, 1, "", NULL);
    anvil_build_ret_void(ctx);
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

static void test_pc_relative(void)
{
    static const struct {
        anvil_arch_t arch;
        anvil_cpu_model_t cpu;
        const char *name;
        bool pc_relative;
    } cases[] = {
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "ppc64le power10", true},
        {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "ppc64le power9", false},
        {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER10, "ppc64 power10 (ELFv1)", false},
    };
    /* A sibling call jumps without the TOC (the callee may change r2, which the function then does too). */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", SIBLING, "a sibling call", "\tb s@notoc", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", SIBLING, "a sibling call", "\t.localentry f, 1", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "power9", SIBLING, "a sibling call", "\tb s\n", NULL, true);
    expect(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER10, "power10", SIBLING, "a sibling call", "\tb s\n", NULL, true);
    /* A function that does not call keeps r2: no marking. */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_LOAD, "a global's value", "\t.localentry", NULL, false);
    /* Accesses spell the symbol PC-relative; an address escaping is built by pla. */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_LOAD, "a global's value", "\tplwa", "counter@pcrel", true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_LOAD, "a global's update", "\tpstw", "counter@pcrel", true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_LOAD, "a global's value", "\tpla", NULL, false);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "power9", GLOBAL_LOAD, "a global's value", "\tplwa", NULL, false);
    expect(ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_LOAD, "a global's value", "\tplwa", NULL, false);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_ADDRESS, "a global's address", "\tpla", "counter@pcrel", true);
    /* The displacement joins the symbol's offset; pld and pstd take any byte offset, where ld and std take multiples of 4. */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_FIELDS, "a field at byte 6", "\tpld", "bytes+6@pcrel", true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_FIELDS, "a field at byte 14", "\tpstd", "bytes+14@pcrel", true);
    /* A symbol another module may define stays behind its GOT entry. */
    reloc_model = ANVIL_RELOC_PIC;
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", EXTERN_FIELD, "an external array", "\tpld", "ext@got@pcrel", true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", EXTERN_FIELD, "an external array", "\tpld", "ext+8@pcrel", false);
    reloc_model = ANVIL_RELOC_DEFAULT;
    /* An address that is also a value keeps its register. */
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_ESCAPES, "an escaping global", "\tpla", "counter@pcrel", true);
    /* Byte-reversed accesses are X-form only, with no prefixed form: the address goes into a register.  Without
     * brw the swaps fold into the accesses. */
    disabled_features = ANVIL_FEATURE_PPC_ISA310;
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_SWAPPED, "a byte-reversed store", "\tstwbrx", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_SWAPPED, "a byte-reversed load", "\tlwbrx", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10", GLOBAL_SWAPPED, "a byte-reversed global", "\tpla", "counter@pcrel", true);
    disabled_features = 0;
    /* Prefixed forms without PC-relative code: TOC-based ELFv2 code that still takes paddi. */
    disabled_features = ANVIL_FEATURE_PPC_PCREL;
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10 without PC-relative code", GLOBAL_LOAD, "a global's value", "\tplwa", NULL, false);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10 without PC-relative code", GLOBAL_LOAD, "a global's address", "\taddis", "@toc@ha", true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10 without PC-relative code", SIBLING, "a sibling call", "\tb s\n", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER10, "power10 without PC-relative code", WIDE_ADD, "an add of 100000", "\tpaddi", NULL, true);
    disabled_features = 0;
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "power9", GLOBAL_SWAPPED, "a byte-reversed load", "\tlwbrx", NULL, true);
    expect(ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER9, "power9", GLOBAL_SWAPPED, "a byte-reversed global", "\tlwbrx", "@toc@l", false);
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
        char *assembly = calls(cases[c].arch, cases[c].cpu);
        bool pc = cases[c].pc_relative;
        bool valid = assembly && (strstr(assembly, "\tbl work@notoc\n") != NULL) == pc && (strstr(assembly, "\tbl work\n\tnop\n") != NULL) == !pc &&
                     has_line(assembly, "\tplwa ", "counter@pcrel") == pc && has_line(assembly, "\t.localentry f, 1", NULL) == pc &&
                     has_line(assembly, "\tstd %r2, ", NULL) == !pc &&
                     (cases[c].arch != ANVIL_ARCH_PPC64LE || has_line(assembly, "\tmtctr %r12", NULL));
        char message[160];
        snprintf(message, sizeof(message), "%s: %s", cases[c].name,
                 pc ? "calls with @notoc, PC-relative loads, .localentry 1, no TOC save" : "calls with a nop after, addresses and calls through the TOC");
        CHECK(valid, message);
        if (!valid && assembly)
            fprintf(stderr, "%s\n", assembly);
        free(assembly);
    }
}

/* A leaf whose printer calls a conversion helper, or reads LR for a
 * 32-bit position-independent address, saves LR in a frame of its own. */
static void test_frame_records(void)
{
    expect(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4E, "7450", DOUBLE_TO_UNSIGNED, "a helper conversion in a leaf", "\tstw %r0, ", "(%r1)", true);
    reloc_model = ANVIL_RELOC_PIC;
    expect(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4E, "7450", GLOBAL_ADDRESS, "a PIC address in a leaf", "\tstw %r0, ", "(%r1)", true);
    expect(ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4E, "7450", WORDS_DOUBLE, "a PIC pooled constant in a leaf", "\tstw %r0, ", "(%r1)", true);
    reloc_model = ANVIL_RELOC_DEFAULT;
}

int main(void)
{
    test_frame_records();
    test_pc_relative();
    test_prefixed_reach();
    test_direct_moves();
    test_fp_constants();
    test_fixed_point();
    test_fp_selects();
    if (failures) {
        fprintf(stderr, "ppc_isa_forms_regression: %d failure(s)\n", failures);
        return 1;
    }
    printf("ppc_isa_forms_regression: all checks passed\n");
    return 0;
}
