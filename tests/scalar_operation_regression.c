/* Table-priced scalar operations and cold placement: FSQRT runs as the
 * square-root instruction each target's CPU model has (and is priced 0
 * where it has none), folds on IEEE constants and packs into lanes;
 * division by constants becomes a multiply-high sequence that computes the
 * exact quotient and remainder; cold blocks follow the rest of the
 * function. */
#include <anvil/anvil_internal.h>
#include <anvil/anvil_analysis.h>
#include <anvil/anvil_debug.h>
#include <anvil/anvil_opt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;   /* 0: the architecture's default */
    const char *scalar;      /* expected mnemonic, NULL: priced 0 */
    const char *lanes;       /* v2f64 form, NULL: none */
} sqrt_case_t;

static const sqrt_case_t cases[] = {
    {ANVIL_ARCH_X86_64, 0, "sqrtsd", "sqrtpd"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "fsqrt", NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "sqrtsd", "sqrtpd"},
    {ANVIL_ARCH_ARM64, 0, "fsqrt d", "fsqrt v"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER8, "fsqrt ", "xvsqrtdp"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, "fsqrt ", "xvsqrtdp"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_970, "fsqrt ", NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, NULL, NULL},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G3, NULL, NULL},
    /* SystemZ: BFP square roots for IEEE values (z/Architecture's default
     * format); S/390 defaults to HFP, S/370 has no BFP. */
    {ANVIL_ARCH_ZARCH, 0, "SQDBR ", NULL},
    {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, NULL, NULL},
    {ANVIL_ARCH_S370, 0, NULL, NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68020, "fsqrt.x ", NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68040, "fdsqrt.x ", NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_5475, "fdsqrt.d ", NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68000, NULL, NULL},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_5208, NULL, NULL},
};

static anvil_ctx_t *target_ctx(const sqrt_case_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    if (ctx && target->cpu)
        anvil_ctx_set_cpu(ctx, target->cpu);
    return ctx;
}

/* double root(double x) { return fsqrt(x); }, and its lane form. */
static bool run_sqrt_case(const sqrt_case_t *target, bool vector)
{
    anvil_ctx_t *ctx = target_ctx(target);
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *type = vector ? anvil_type_vector(ctx, f64, 2) : f64;
    const char *expected = vector ? target->lanes : target->scalar;
    unsigned cost = anvil_vector_shape_cost(ctx, ANVIL_OP_FSQRT, type, vector ? ANVIL_VECTOR_SHAPE_LANES : ANVIL_VECTOR_SHAPE_SCALAR);
    bool valid = (cost != 0) == (expected != NULL);
    char *assembly = NULL;
    size_t length = 0;
    if (valid && expected) {
        anvil_module_t *module = anvil_module_create(ctx, "sqrt");
        anvil_type_t *pointer = anvil_type_ptr(ctx, type);
        anvil_type_t *params[] = {vector ? pointer : type};
        anvil_func_t *func = anvil_func_create(module, "root", anvil_type_func(ctx, vector ? anvil_type_void(ctx) : type, params, 1, false),
                                               ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *param = anvil_func_get_param(func, 0);
        if (vector) {
            anvil_value_t *lanes = anvil_build_load(ctx, type, param, "lanes");
            anvil_build_store(ctx, anvil_build_fsqrt(ctx, lanes, "roots"), param);
            anvil_build_ret_void(ctx);
        } else {
            anvil_build_ret(ctx, anvil_build_fsqrt(ctx, param, "root"));
        }
        valid = anvil_func_verify(func, NULL, 0) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly &&
                strstr(assembly, expected);
        anvil_module_destroy(module);
    }
    if (!valid)
        fprintf(stderr, "sqrt failure: arch=%d cpu=%d vector=%d cost=%u expected=%s\n%s\n", (int)target->arch, (int)target->cpu, vector,
                cost, expected ? expected : "(none)", assembly ? assembly : "");
    free(assembly);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Fused multiply-adds where the CPU model has them: a(a, b, c) = a * b + c
 * returns in a's register, b(a, b, c) = b * c + a in the addend's, and
 * lanes(p) stores p[0] * p[1] + p[2], then p[2] into p[3], so the addend stays
 * live and the result takes a multiplicand's register.  Each prints one
 * instruction in the form that keeps its operands in place (`multiplied`
 * when the result is a multiplicand's register), with no register copy;
 * on x86 p[1] is its memory operand (the 132 form). */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *multiplied, *accumulated, *lanes;  /* NULL: priced 0 */
    const char *copy;                              /* must not appear */
} fma_case_t;

static const fma_case_t fma_cases[] = {
    {ANVIL_ARCH_X86_64, ANVIL_CPU_X86_64_HASWELL, "vfmadd213sd %xmm2, %xmm1, %xmm0", "vfmadd231sd %xmm2, %xmm1, %xmm0", "vfmadd132pd 16(%rdi), %xmm2, %xmm0", "movaps"},
    {ANVIL_ARCH_X86_64, 0, NULL, NULL, NULL, NULL},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_64_HASWELL, "vfmadd2", "vfmadd2", "vfmadd132pd 16(", "movaps"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, NULL, NULL, NULL, NULL},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, "fmadd ", "fmadd ", "xvmaddmdp", "xxlor"},
};

static bool run_fma_case(const fma_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_type_t *f64 = anvil_type_f64(ctx), *lanes = anvil_type_vector(ctx, f64, 2);
    bool scalar = anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, f64, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
    bool vector = anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, lanes, ANVIL_VECTOR_SHAPE_LANES) != 0;
    bool valid = scalar == (test->multiplied != NULL) && vector == (test->lanes != NULL);
    char *assembly = NULL;
    size_t length = 0;
    anvil_module_t *module = anvil_module_create(ctx, "fma");
    if (valid && scalar) {
        anvil_type_t *params[] = {f64, f64, f64};
        anvil_type_t *type = anvil_type_func(ctx, f64, params, 3, false);
        const char *names[] = {"multiplied", "accumulated"};
        for (size_t form = 0; form < 2; form++) {
            anvil_func_t *func = anvil_func_create(module, names[form], type, ANVIL_LINK_EXTERNAL);
            anvil_set_insert_point(ctx, func->entry);
            anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1), *c = anvil_func_get_param(func, 2);
            anvil_build_ret(ctx, form ? anvil_build_fma(ctx, b, c, a, "fused") : anvil_build_fma(ctx, a, b, c, "fused"));
        }
    }
    if (valid && vector) {
        anvil_type_t *params[] = {anvil_type_ptr(ctx, lanes)};
        anvil_func_t *func = anvil_func_create(module, "lanes", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *p = anvil_func_get_param(func, 0), *operands[3];
        for (int64_t index = 0; index < 3; index++) {
            anvil_value_t *offset = anvil_const_i64(ctx, index);
            operands[index] = anvil_build_load(ctx, lanes, anvil_build_gep(ctx, lanes, p, &offset, 1, "at"), "lane");
        }
        anvil_build_store(ctx, anvil_build_fma(ctx, operands[0], operands[1], operands[2], "fused"), p);
        anvil_value_t *last = anvil_const_i64(ctx, 3);
        anvil_build_store(ctx, operands[2], anvil_build_gep(ctx, lanes, p, &last, 1, "at"));
        anvil_build_ret_void(ctx);
    }
    if (valid && (scalar || vector)) {
        valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        const char *multiplied = valid && scalar ? strstr(assembly, "multiplied:") : NULL;
        const char *accumulated = valid && scalar ? strstr(assembly, "accumulated:") : NULL;
        valid = valid && (!scalar || (multiplied && accumulated && strstr(multiplied, test->multiplied) && strstr(accumulated, test->accumulated))) &&
                (!vector || strstr(assembly, test->lanes)) && !strstr(assembly, test->copy);
    }
    if (!valid)
        fprintf(stderr, "fma failure: arch=%d cpu=%d scalar=%d vector=%d\n%s\n", (int)test->arch, (int)test->cpu, scalar, vector, assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* fsqrt of a non-negative IEEE constant folds; a negative one stays (its
 * NaN is the target's). */
static bool run_fold_case(double operand, bool folds, double expected)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "fold");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_func_t *func = anvil_func_create(module, "constant", anvil_type_func(ctx, f64, NULL, 0, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_ret(ctx, anvil_build_fsqrt(ctx, anvil_const_f64(ctx, operand), "root"));
    anvil_pass_result_t status = anvil_pass_const_fold(func);
    anvil_instr_t *ret = func->entry->last;
    anvil_value_t *value = ret && ret->num_operands == 1 ? ret->operands[0] : NULL;
    bool folded = value && value->kind == ANVIL_VAL_CONST_FLOAT;
    bool valid = status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) && folded == folds && (!folded || value->data.f == expected);
    if (!valid)
        fprintf(stderr, "sqrt fold failure: operand=%g folds=%d\n", operand, folds);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

typedef enum {
    SUM_OF_SQUARES, /* x * x + y * y */
    ROOT,           /* fsqrt(x) */
    ABSOLUTE,       /* fabs(x) */
    UNSIGNED,       /* uitofp(n) */
    FUSED,          /* fma(x, x, fabs(y)) */
    WIDENED,        /* fpext(fptrunc(x * x)) */
    PRODUCT,        /* x * y: either sign */
    QUOTIENT,       /* (x * x) / (y * y): x / -0.0 is -inf */
    DIFFERENCE,     /* x * x - y * y */
    FUSED_ANY,      /* fma(x, x, y): y may be negative */
    FUSED_FACTORS,  /* fma(x, y, fabs(y)) */
    FACTORS,        /* fabs(x) * fsqrt(y) */
    FACTOR_ANY,     /* fabs(x) * y */
    WIDENED_ANY,    /* fpext(fptrunc(x)) */
    NARROW,         /* f32: fptrunc(x) * fptrunc(x) */
    WIDE_UNSIGNED   /* uitofp(zext(n) to u64) */
} sign_shape_t;

typedef struct {
    sign_shape_t shape;
    anvil_fcmp_pred_t predicate;
    bool swapped;    /* the constant on the left */
    double constant;
    int folds;       /* -1: stays, else the constant result */
} sign_case_t;

static const sign_case_t sign_cases[] = {
    {SUM_OF_SQUARES, ANVIL_FCMP_OLT, false, 0.0, 0},  {SUM_OF_SQUARES, ANVIL_FCMP_OLT, false, -0.0, 0},
    {SUM_OF_SQUARES, ANVIL_FCMP_OLT, false, -2.0, 0}, {SUM_OF_SQUARES, ANVIL_FCMP_UGE, false, 0.0, 1},
    {SUM_OF_SQUARES, ANVIL_FCMP_OGT, true, 0.0, 0},   {SUM_OF_SQUARES, ANVIL_FCMP_ULE, true, 0.0, 1},
    {ROOT, ANVIL_FCMP_OLT, false, 0.0, 0},            {ABSOLUTE, ANVIL_FCMP_OLT, false, 0.0, 0},
    {UNSIGNED, ANVIL_FCMP_OLT, false, 0.0, 0},        {FUSED, ANVIL_FCMP_OLT, false, 0.0, 0},
    {WIDENED, ANVIL_FCMP_OLT, false, 0.0, 0},         {SUM_OF_SQUARES, ANVIL_FCMP_OLT, false, 1.0, -1},
    {SUM_OF_SQUARES, ANVIL_FCMP_OLE, false, 0.0, -1}, {SUM_OF_SQUARES, ANVIL_FCMP_ULT, false, 0.0, -1},
    {SUM_OF_SQUARES, ANVIL_FCMP_OLT, true, 0.0, -1},  {PRODUCT, ANVIL_FCMP_OLT, false, 0.0, -1},
    {QUOTIENT, ANVIL_FCMP_OLT, false, 0.0, -1},       {DIFFERENCE, ANVIL_FCMP_OLT, false, 0.0, -1},
    {FUSED_ANY, ANVIL_FCMP_OLT, false, 0.0, -1},      {FUSED_FACTORS, ANVIL_FCMP_OLT, false, 0.0, -1},
    {FACTORS, ANVIL_FCMP_OLT, false, 0.0, 0},         {FACTOR_ANY, ANVIL_FCMP_OLT, false, 0.0, -1},
    {WIDENED_ANY, ANVIL_FCMP_OLT, false, 0.0, -1},    {NARROW, ANVIL_FCMP_OLT, false, 0.0, 0},
    {NARROW, ANVIL_FCMP_UGE, true, 0.0, -1},          {WIDE_UNSIGNED, ANVIL_FCMP_OLT, false, 0.0, 0},
};

/* A compare of a value never ordered below zero with a constant c <= 0
 * folds: `v < c` false, `v u>= c` true, either way round, where f64 is
 * IEEE (z/Architecture included); other values, predicates and constants
 * stay, and so does every compare under HFP (S/370). */
static bool run_sign_case(anvil_arch_t arch, const sign_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "sign");
    anvil_type_t *f64 = anvil_type_f64(ctx), *f32 = anvil_type_f32(ctx), *i1 = anvil_type_i1(ctx);
    anvil_type_t *params[] = {f64, f64, anvil_type_u32(ctx)};
    anvil_func_t *func = anvil_func_create(module, "sign", anvil_type_func(ctx, i1, params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_func_get_param(func, 0), *y = anvil_func_get_param(func, 1), *n = anvil_func_get_param(func, 2);
    anvil_value_t *xx = anvil_build_fmul(ctx, x, x, "xx"), *yy = anvil_build_fmul(ctx, y, y, "yy"), *value = NULL;
    switch (test->shape) {
    case SUM_OF_SQUARES: value = anvil_build_fadd(ctx, xx, yy, "sum"); break;
    case ROOT: value = anvil_build_fsqrt(ctx, x, "root"); break;
    case ABSOLUTE: value = anvil_build_fabs(ctx, x, "abs"); break;
    case UNSIGNED: value = anvil_build_uitofp(ctx, n, f64, "converted"); break;
    case FUSED: value = anvil_build_fma(ctx, x, x, anvil_build_fabs(ctx, y, "abs"), "fused"); break;
    case WIDENED: value = anvil_build_fpext(ctx, anvil_build_fptrunc(ctx, xx, f32, "narrow"), f64, "wide"); break;
    case PRODUCT: value = anvil_build_fmul(ctx, x, y, "product"); break;
    case QUOTIENT: value = anvil_build_fdiv(ctx, xx, yy, "quotient"); break;
    case DIFFERENCE: value = anvil_build_fsub(ctx, xx, yy, "difference"); break;
    case FUSED_ANY: value = anvil_build_fma(ctx, x, x, y, "fused"); break;
    case FUSED_FACTORS: value = anvil_build_fma(ctx, x, y, anvil_build_fabs(ctx, y, "abs"), "fused"); break;
    case FACTORS: value = anvil_build_fmul(ctx, anvil_build_fabs(ctx, x, "abs"), anvil_build_fsqrt(ctx, y, "root"), "product"); break;
    case FACTOR_ANY: value = anvil_build_fmul(ctx, anvil_build_fabs(ctx, x, "abs"), y, "product"); break;
    case WIDENED_ANY: value = anvil_build_fpext(ctx, anvil_build_fptrunc(ctx, x, f32, "narrow"), f64, "wide"); break;
    case NARROW: {
        anvil_value_t *narrow = anvil_build_fptrunc(ctx, x, f32, "narrow");
        value = anvil_build_fmul(ctx, narrow, narrow, "square");
        break;
    }
    case WIDE_UNSIGNED: value = anvil_build_uitofp(ctx, anvil_build_zext(ctx, n, anvil_type_u64(ctx), "wide"), f64, "converted"); break;
    }
    /* `c u>= v` (NARROW, swapped UGE) holds only where v is a zero or a
     * NaN: it stays. */
    anvil_value_t *constant = test->shape == NARROW ? anvil_const_f32(ctx, (float)test->constant) : anvil_const_f64(ctx, test->constant);
    anvil_value_t *compared = test->swapped ? anvil_build_fcmp(ctx, test->predicate, constant, value, "below")
                                            : anvil_build_fcmp(ctx, test->predicate, value, constant, "below");
    anvil_build_ret(ctx, compared);
    anvil_pass_result_t status = anvil_pass_const_fold(func);
    anvil_instr_t *ret = func->entry->last;
    anvil_value_t *result = ret && ret->num_operands == 1 ? ret->operands[0] : NULL;
    bool ieee = anvil_fp_format_is_ieee(anvil_ctx_get_fp_format(ctx));
    int expected = ieee ? test->folds : -1;
    int got = result && result->kind == ANVIL_VAL_CONST_INT ? (int)result->data.i : -1;
    bool valid = status != ANVIL_PASS_RUN_ERROR && anvil_func_verify(func, NULL, 0) && got == expected;
    if (!valid)
        fprintf(stderr, "sign fold failure: arch=%d shape=%d predicate=%d swapped=%d constant=%g got=%d expected=%d\n", (int)arch, (int)test->shape,
                (int)test->predicate, (int)test->swapped, test->constant, got, expected);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* Division by a constant: strength_reduce rewrites `n op d` into the
 * multiply-high sequence (no division left), and const_fold evaluates that
 * sequence to exactly n / d or n % d for every operand pair. */
static anvil_value_t *division_constant(anvil_ctx_t *ctx, unsigned bits, bool is_signed, uint64_t value)
{
    if (bits == 32)
        return is_signed ? anvil_const_i32(ctx, (int32_t)value) : anvil_const_u32(ctx, (uint32_t)value);
    return is_signed ? anvil_const_i64(ctx, (int64_t)value) : anvil_const_u64(ctx, value);
}

static bool run_division_case(anvil_type_t *(*make_type)(anvil_ctx_t *), unsigned bits, bool is_signed)
{
    static const int64_t divisors[] = {3, 5, 6, 7, 10, 11, 12, 25, 60, 100, 641, 1000, 6700417, 1000000007, 0x7fffffff, -3, -7, -10, -1000};
    static const uint64_t dividends[] = {0, 1, 2, 6, 7, 9, 10, 99, 1000, 0x7ffffffe, 0x7fffffff, 0x80000000u, 0xfffffffeu, 0xffffffffu,
                                         0x123456789abcdefull, 0x7fffffffffffffffull, 0x8000000000000001ull, 0xfffffffffffffff9ull,
                                         0xffffffffffffffffull};
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "division");
    anvil_type_t *type = make_type(ctx);
    uint64_t mask = bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1, sign = UINT64_C(1) << (bits - 1);
    bool valid = true;
    for (size_t di = 0; valid && di < sizeof(divisors) / sizeof(divisors[0]); di++) {
        uint64_t d = (uint64_t)divisors[di] & mask;
        for (size_t ni = 0; valid && ni < sizeof(dividends) / sizeof(dividends[0]); ni++) {
            for (int remainder = 0; valid && remainder < 2; remainder++) {
                uint64_t n = dividends[ni] & mask, expected;
                if (is_signed) {
                    int64_t sn = (int64_t)(n & sign ? n | ~mask : n), sd = (int64_t)(d & sign ? d | ~mask : d);
                    expected = (uint64_t)(remainder ? sn % sd : sn / sd) & mask;
                } else {
                    expected = remainder ? n % d : n / d;
                }
                char name[48];
                snprintf(name, sizeof(name), "divide_%zu_%zu_%d", di, ni, remainder);
                anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, type, NULL, 0, false), ANVIL_LINK_INTERNAL);
                if (!(valid = func != NULL))
                    break;
                anvil_set_insert_point(ctx, func->entry);
                anvil_value_t *left = division_constant(ctx, bits, is_signed, n), *right = division_constant(ctx, bits, is_signed, d);
                anvil_op_t op = is_signed ? (remainder ? ANVIL_OP_SMOD : ANVIL_OP_SDIV) : (remainder ? ANVIL_OP_UMOD : ANVIL_OP_UDIV);
                anvil_value_t *result = op == ANVIL_OP_SMOD ? anvil_build_smod(ctx, left, right, "r")
                                        : op == ANVIL_OP_SDIV ? anvil_build_sdiv(ctx, left, right, "q")
                                        : op == ANVIL_OP_UMOD ? anvil_build_umod(ctx, left, right, "r")
                                                              : anvil_build_udiv(ctx, left, right, "q");
                anvil_build_ret(ctx, result);
                bool divides = false;
                valid = anvil_pass_strength_reduce(func) == ANVIL_PASS_RUN_CHANGED;
                for (anvil_instr_t *instr = func->entry->first; valid && instr; instr = instr->next)
                    divides |= instr->op == op;
                while (valid && anvil_pass_const_fold(func) == ANVIL_PASS_RUN_CHANGED) {
                }
                anvil_instr_t *ret = func->entry->last;
                anvil_value_t *value = ret && ret->num_operands == 1 ? ret->operands[0] : NULL;
                valid = valid && !divides && anvil_func_verify(func, NULL, 0) && value && value->kind == ANVIL_VAL_CONST_INT &&
                        (anvil_const_int_unsigned_value(value) & mask) == expected;
                if (!valid) {
                    fprintf(stderr, "division failure: bits=%u signed=%d remainder=%d n=%llx d=%llx expected=%llx\n", bits, is_signed, remainder,
                            (unsigned long long)n, (unsigned long long)d, (unsigned long long)expected);
                    anvil_dump_func(stderr, func);
                }
            }
        }
    }
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* (x << k) | (x >> (32 - k)) becomes a rotate where the target has one
 * (constant and variable counts), a select of integers a conditional move
 * fused with its compare, and both functions are leaves without a frame. */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *rotate_constant, *rotate_variable, *select, *frame;  /* frame: must not appear */
} lowering_case_t;

static const lowering_case_t lowering_cases[] = {
    {ANVIL_ARCH_X86_64, 0, "roll $5", "roll %cl", "cmovg", "pushq %rbp"},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "roll $5", "roll %cl", "cmovg", "pushl %ebp"},
    /* z/Architecture: RLL takes the count as a displacement (immediate or
     * base register); a select branches (no frame string to exclude). */
    {ANVIL_ARCH_ZARCH, 0, "RLL   R2,R2,5", "RLL   R2,R2,0(R", "JNH   ", "\x01"},
    {ANVIL_ARCH_ARM64, 0, "ror w0, w0, #27", "neg w16", "csel w0", "stp x29"},
    {ANVIL_ARCH_PPC64LE, ANVIL_CPU_PPC64_POWER8, "rotlwi", "rotlw ", "isel", "mflr"},
    {ANVIL_ARCH_PPC64, ANVIL_CPU_PPC64_POWER4, "rotlwi", "rotlw ", "bc ", "mflr"},
};

static bool run_lowering_case(const lowering_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "lowering");
    anvil_type_t *u32 = anvil_type_u32(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {u32, u32};
    anvil_func_t *constant = anvil_func_create(module, "rotate_constant", anvil_type_func(ctx, u32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *variable = anvil_func_create(module, "rotate_variable", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_type_t *pick_params[] = {i32, i32};
    anvil_func_t *pick = anvil_func_create(module, "maximum", anvil_type_func(ctx, i32, pick_params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_func_t *funcs[] = {constant, variable};
    for (size_t index = 0; index < 2; index++) {
        anvil_func_t *func = funcs[index];
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *x = anvil_func_get_param(func, 0);
        anvil_value_t *k = index ? anvil_func_get_param(func, 1) : anvil_const_u32(ctx, 5);
        anvil_value_t *rest = index ? anvil_build_sub(ctx, anvil_const_u32(ctx, 32), k, "rest") : anvil_const_u32(ctx, 27);
        anvil_value_t *left = anvil_build_shl(ctx, x, k, "left"), *right = anvil_build_shr(ctx, x, rest, "right");
        anvil_build_ret(ctx, anvil_build_or(ctx, left, right, "rotated"));
    }
    anvil_set_insert_point(ctx, pick->entry);
    anvil_value_t *a = anvil_func_get_param(pick, 0), *b = anvil_func_get_param(pick, 1);
    anvil_build_ret(ctx, anvil_build_select(ctx, anvil_build_cmp_gt(ctx, a, b, "greater"), a, b, "maximum"));

    bool rotated = anvil_pass_strength_reduce(constant) == ANVIL_PASS_RUN_CHANGED && anvil_pass_strength_reduce(variable) == ANVIL_PASS_RUN_CHANGED &&
                   constant->entry->last->operands[0]->data.instr->op == ANVIL_OP_ROTL &&
                   variable->entry->last->operands[0]->data.instr->op == ANVIL_OP_ROTL;
    char *assembly = NULL;
    size_t length = 0;
    bool valid = rotated && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && strstr(assembly, test->rotate_constant) &&
                 strstr(assembly, test->rotate_variable) && strstr(assembly, test->select) && !strstr(assembly, test->frame);
    if (!valid)
        fprintf(stderr, "lowering failure: arch=%d rotated=%d\n%s\n", (int)test->arch, rotated, assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* S/390 (ESA/390) has no RLL here: the rotate is not formed and the
 * shifts stay. */
static bool run_no_rotate_case(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_S390, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "no_rotate");
    anvil_type_t *u32 = anvil_type_u32(ctx);
    anvil_type_t *params[] = {u32};
    anvil_func_t *func = anvil_func_create(module, "rotate_constant", anvil_type_func(ctx, u32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *x = anvil_func_get_param(func, 0);
    anvil_value_t *left = anvil_build_shl(ctx, x, anvil_const_u32(ctx, 5), "left"), *right = anvil_build_shr(ctx, x, anvil_const_u32(ctx, 27), "right");
    anvil_build_ret(ctx, anvil_build_or(ctx, left, right, "rotated"));
    anvil_pass_strength_reduce(func);
    char *assembly = NULL;
    size_t length = 0;
    bool valid = func->entry->last->operands[0]->data.instr->op != ANVIL_OP_ROTL && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK &&
                 assembly && !strstr(assembly, "RLL");
    if (!valid)
        fprintf(stderr, "S/390 rotate failure\n%s\n", assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* x86-64 FMA3 with an operand loaded just before (a, b in XMM0 and XMM1, p
 * in RDI, the result in XMM0): the load is the instruction's memory
 * operand, the addend of the 213 form, a multiplicand of the 231 form when
 * XMM0 holds the addend, of the 132 form when it holds the other one. */
static bool run_fma_memory_case(void)
{
    static const char *const expected[] = {"vfmadd213sd (%rdi), %xmm1, %xmm0", "vfmadd231sd (%rdi), %xmm1, %xmm0", "vfmadd132sd (%rdi), %xmm1, %xmm0"};
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_64_HASWELL);
    anvil_module_t *module = anvil_module_create(ctx, "fma_memory");
    anvil_type_t *f64 = anvil_type_f64(ctx);
    anvil_type_t *params[] = {f64, f64, anvil_type_ptr(ctx, f64)};
    char *assembly = NULL;
    size_t length = 0;
    for (int form = 0; form < 3; form++) {
        char name[16];
        snprintf(name, sizeof(name), "form%d", form);
        anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, f64, params, 3, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_value_t *loaded = anvil_build_load(ctx, f64, anvil_func_get_param(func, 2), "loaded");
        anvil_value_t *fused = form == 0   ? anvil_build_fma(ctx, a, b, loaded, "fused")
                               : form == 1 ? anvil_build_fma(ctx, loaded, b, a, "fused")
                                           : anvil_build_fma(ctx, loaded, a, b, "fused");
        anvil_build_ret(ctx, fused);
    }
    bool valid = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
    for (int form = 0; valid && form < 3; form++)
        valid = strstr(assembly, expected[form]) != NULL;
    valid = valid && !strstr(assembly, "movsd (%rdi)");
    if (!valid)
        fprintf(stderr, "fma memory operand failure\n%s\n", assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* The high half of a product, unsigned and signed, 32 and 64 bits, where
 * the target prices it (the operation is legal only there).  z/Architecture
 * multiplies into the R0/R1 pair (MLR, MR, MLGR; MGRK for a signed 64-bit
 * product from z14, MLGR corrected by the signs before it), S/370 and
 * S/390 words only, through MR (corrected for the unsigned one). */
typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *expected[4]; /* u32, i32, u64, i64 (NULL: not priced) */
    const char *absent;
} multiply_high_case_t;

static const multiply_high_case_t multiply_high_cases[] = {
    {ANVIL_ARCH_ZARCH, 0, {"MLR   R0,", "MR    R0,", "MLGR  R0,", "MLGR  R0,"}, "MGRK"},
    {ANVIL_ARCH_ZARCH, ANVIL_CPU_ZARCH_Z14, {"MLR   R0,", "MR    R0,", "MLGR  R0,", "MGRK  R0,"}, NULL},
    {ANVIL_ARCH_S390, 0, {"MR    R0,", "MR    R0,", NULL, NULL}, "MLR"},
    {ANVIL_ARCH_S370, 0, {"MR    R0,", "MR    R0,", NULL, NULL}, "MLR"},
    {ANVIL_ARCH_X86_64, 0, {"mull ", "imull ", "mulq ", "imulq "}, NULL},
    {ANVIL_ARCH_ARM64, 0, {"umull ", "smull ", "umulh ", "smulh "}, NULL},
    {ANVIL_ARCH_PPC64LE, 0, {"mulhwu ", "mulhw ", "mulhdu ", "mulhd "}, NULL},
};

static bool run_multiply_high_case(const multiply_high_case_t *test)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(test->arch, NULL);
    if (test->cpu)
        anvil_ctx_set_cpu(ctx, test->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "multiply_high");
    anvil_type_t *types[] = {anvil_type_u32(ctx), anvil_type_i32(ctx), anvil_type_u64(ctx), anvil_type_i64(ctx)};
    static const char *const names[] = {"high_u32", "high_i32", "high_u64", "high_i64"};
    bool priced = true;
    for (size_t form = 0; form < 4; form++) {
        anvil_op_t op = form % 2 ? ANVIL_OP_SMULH : ANVIL_OP_UMULH;
        priced &= (anvil_vector_shape_cost(ctx, op, types[form], ANVIL_VECTOR_SHAPE_SCALAR) != 0) == (test->expected[form] != NULL);
        if (!test->expected[form])
            continue;
        anvil_type_t *params[] = {types[form], types[form]};
        anvil_func_t *func = anvil_func_create(module, names[form], anvil_type_func(ctx, types[form], params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, func->entry);
        anvil_value_t *a = anvil_func_get_param(func, 0), *b = anvil_func_get_param(func, 1);
        anvil_build_ret(ctx, form % 2 ? anvil_build_smulh(ctx, a, b, "high") : anvil_build_umulh(ctx, a, b, "high"));
    }
    char *assembly = NULL;
    size_t length = 0;
    bool valid = priced && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!test->absent || !strstr(assembly, test->absent));
    for (size_t form = 0; valid && form < 4; form++)
        valid = !test->expected[form] || strstr(assembly, test->expected[form]);
    if (!valid)
        fprintf(stderr, "multiply high failure: arch=%d cpu=%d\n%s\n", (int)test->arch, (int)test->cpu, assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* for (i = 0; i < n; i++) s += v[i].b;  with sizeof(*v) = 24: the address
 * becomes a pointer stream advancing 24 bytes per iteration (no multiply);
 * an 8-byte element keeps its scaled index, and the bounded int index is
 * widened (no extension per iteration); i != n (no bound) with a narrow
 * index stays as it is. */
static bool run_loop_strength_case(anvil_arch_t arch, unsigned fields, bool bounded, bool expect_stream)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "strength");
    anvil_type_t *i64 = anvil_type_i64(ctx), *i32 = anvil_type_i32(ctx);
    anvil_type_t *members[] = {i64, i64, i64};
    anvil_type_t *record = fields == 1 ? i64 : anvil_type_struct(ctx, "record", members, fields);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, record), i32};
    anvil_func_t *func = anvil_func_create(module, "sum", anvil_type_func(ctx, i64, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *header = anvil_block_create(func, "header"), *body = anvil_block_create(func, "body"), *exit = anvil_block_create(func, "exit");
    anvil_set_insert_point(ctx, func->entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i32, "i"), *total = anvil_build_phi(ctx, i64, "total");
    anvil_value_t *more = bounded ? anvil_build_cmp_lt(ctx, index, anvil_func_get_param(func, 1), "more")
                                  : anvil_build_cmp_ne(ctx, index, anvil_func_get_param(func, 1), "more");
    anvil_build_br_cond(ctx, more, body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *indices[] = {index, anvil_const_i32(ctx, 1)};
    anvil_value_t *address = anvil_build_gep(ctx, record, anvil_func_get_param(func, 0), indices, fields == 1 ? 1 : 2, "field");
    anvil_value_t *sum = anvil_build_add(ctx, total, anvil_build_load(ctx, i64, address, "value"), "sum");
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i32(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i32(ctx, 0), func->entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_phi_add_incoming(total, anvil_const_i64(ctx, 0), func->entry);
    anvil_phi_add_incoming(total, sum, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret(ctx, total);

    anvil_pass_result_t status = anvil_pass_loop_strength(func);
    bool cleaned = anvil_pass_dce(func) != ANVIL_PASS_RUN_ERROR;
    char error[256] = {0};
    char *assembly = NULL;
    size_t length = 0;
    bool valid = cleaned && anvil_func_verify(func, error, sizeof(error)) && status == (bounded ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED) &&
                 anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly && (!expect_stream || !strstr(assembly, "imul"));
    /* Widened: n is extended once, before the loop, and nothing else. */
    const char *first = valid && bounded && arch == ANVIL_ARCH_X86_64 ? strstr(assembly, "movslq") : NULL;
    valid = valid && (!first || !strstr(first + 1, "movslq") || !bounded);
    if (!valid) {
        fprintf(stderr, "loop strength failure: arch=%d fields=%u bounded=%d status=%d error=%s\n%s\n", (int)arch, fields, bounded, status, error,
                assembly ? assembly : "");
        anvil_dump_module(stderr, module);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* fib(n) = n < 2 ? n : fib(n - 1) + fib(n - 2): the tail call becomes a
 * jump back with n - 2, fib(n - 1) accumulating (one self-call left);
 * with an alloca in the function the recursion keeps its frames. */
static bool run_tail_recursion_case(bool with_alloca)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "recursion");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "fib", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *base = anvil_block_create(func, "base"), *recurse = anvil_block_create(func, "recurse"), *done = anvil_block_create(func, "done");
    anvil_value_t *n = anvil_func_get_param(func, 0);
    anvil_set_insert_point(ctx, func->entry);
    if (with_alloca)
        anvil_build_store(ctx, n, anvil_build_alloca(ctx, i32, "slot"));
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, n, anvil_const_i32(ctx, 2), "small"), base, recurse);
    anvil_set_insert_point(ctx, base);
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, recurse);
    anvil_value_t *first = NULL, *second = NULL;
    anvil_value_t *arg1 = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 1), "n1");
    anvil_build_call_checked(ctx, func->value, &arg1, 1, "first", &first);
    anvil_value_t *arg2 = anvil_build_sub(ctx, n, anvil_const_i32(ctx, 2), "n2");
    anvil_build_call_checked(ctx, func->value, &arg2, 1, "second", &second);
    anvil_value_t *sum = anvil_build_add(ctx, first, second, "sum");
    anvil_build_br(ctx, done);
    anvil_set_insert_point(ctx, done);
    anvil_value_t *result = anvil_build_phi(ctx, i32, "result");
    anvil_phi_add_incoming(result, n, base);
    anvil_phi_add_incoming(result, sum, recurse);
    anvil_build_ret(ctx, result);

    anvil_pass_result_t status = anvil_pass_tail_recursion(func);
    size_t calls = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            calls += instr->op == ANVIL_OP_CALL;
    char error[256] = {0};
    char *assembly = NULL;
    size_t length = 0;
    bool valid = anvil_func_verify(func, error, sizeof(error)) && status == (with_alloca ? ANVIL_PASS_RUN_UNCHANGED : ANVIL_PASS_RUN_CHANGED) &&
                 calls == (with_alloca ? 2u : 1u) && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    if (!valid) {
        fprintf(stderr, "tail recursion failure: alloca=%d status=%d calls=%zu error=%s\n", with_alloca, status, calls, error);
        anvil_dump_module(stderr, module);
    }
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* entry -> (rare | hot); rare -> after_rare -> join; hot -> join.  The
 * cold block and the block only it leads to are laid out last. */
static bool run_cold_layout_case(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86_64, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "cold");
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *params[] = {i32};
    anvil_func_t *func = anvil_func_create(module, "cold", anvil_type_func(ctx, i32, params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_block_t *rare = anvil_block_create(func, "rare");
    anvil_block_t *after_rare = anvil_block_create(func, "after_rare");
    anvil_block_t *hot = anvil_block_create(func, "hot");
    anvil_block_t *join = anvil_block_create(func, "join");
    anvil_block_set_cold(rare, true);
    anvil_set_insert_point(ctx, func->entry);
    anvil_value_t *zero = anvil_build_cmp_eq(ctx, anvil_func_get_param(func, 0), anvil_const_i32(ctx, 0), "zero");
    anvil_build_br_cond(ctx, zero, rare, hot);
    anvil_set_insert_point(ctx, rare);
    anvil_build_br(ctx, after_rare);
    anvil_set_insert_point(ctx, after_rare);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, hot);
    anvil_build_br(ctx, join);
    anvil_set_insert_point(ctx, join);
    anvil_build_ret(ctx, anvil_func_get_param(func, 0));

    anvil_opt_cfg_t cfg;
    bool valid = anvil_func_verify(func, NULL, 0) && anvil_opt_cfg_build(func, &cfg);
    if (valid) {
        valid = anvil_opt_cfg_build_layout(&cfg, NULL, NULL) && cfg.count == 5;
        const anvil_block_t *expected[] = {func->entry, hot, join, rare, after_rare};
        for (size_t position = 0; valid && position < 5; position++)
            valid = cfg.blocks[cfg.layout[position]] == expected[position];
        anvil_opt_cfg_destroy(&cfg);
    }
    char *assembly = NULL;
    size_t length = 0;
    valid = valid && anvil_module_codegen(module, &assembly, &length) == ANVIL_OK;
    if (!valid)
        fprintf(stderr, "cold layout failure\n%s\n", assembly ? assembly : "");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return valid;
}

/* i386 prints scalar FMA3 in XMM registers, so it prices it only with SSE2:
 * a Haswell context with SSE2 disabled (its FP on the x87 stack) has no
 * scalar FMA.  Disabling SSE2 disables what requires it, AVX and FMA among
 * them (anvil_cpu_features_dependent), so x86-64 has none either. */
static bool run_fma_needs_sse2_case(void)
{
    bool valid = true;
    for (int wide = 0; wide < 2; wide++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(wide ? ANVIL_ARCH_X86_64 : ANVIL_ARCH_X86, NULL);
        anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_64_HASWELL);
        bool with_sse2 = anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, anvil_type_f64(ctx), ANVIL_VECTOR_SHAPE_SCALAR) != 0;
        anvil_ctx_disable_feature(ctx, ANVIL_FEATURE_X86_SSE2);
        bool without = anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, anvil_type_f64(ctx), ANVIL_VECTOR_SHAPE_SCALAR) != 0;
        if (!with_sse2 || without) {
            fprintf(stderr, "scalar FMA without SSE2: %s priced %d %d\n", wide ? "x86-64" : "i386", with_sse2, without);
            valid = false;
        }
        anvil_ctx_destroy(ctx);
    }
    return valid;
}

int main(void)
{
    if (!run_fma_needs_sse2_case())
        return 1;
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        if (!run_sqrt_case(&cases[index], false) || !run_sqrt_case(&cases[index], true))
            return 1;
    }
    for (size_t index = 0; index < sizeof(fma_cases) / sizeof(fma_cases[0]); index++) {
        if (!run_fma_case(&fma_cases[index]))
            return 1;
    }
    if (!run_fma_memory_case())
        return 1;
    if (!run_tail_recursion_case(false) || !run_tail_recursion_case(true))
        return 1;
    if (!run_loop_strength_case(ANVIL_ARCH_X86_64, 3, true, true) || !run_loop_strength_case(ANVIL_ARCH_ARM64, 3, true, true) ||
        !run_loop_strength_case(ANVIL_ARCH_X86_64, 1, true, false) || !run_loop_strength_case(ANVIL_ARCH_X86_64, 3, false, false))
        return 1;
    for (size_t index = 0; index < sizeof(lowering_cases) / sizeof(lowering_cases[0]); index++) {
        if (!run_lowering_case(&lowering_cases[index]))
            return 1;
    }
    if (!run_no_rotate_case())
        return 1;
    for (size_t index = 0; index < sizeof(multiply_high_cases) / sizeof(multiply_high_cases[0]); index++) {
        if (!run_multiply_high_case(&multiply_high_cases[index]))
            return 1;
    }
    if (!run_division_case(anvil_type_u32, 32, false) || !run_division_case(anvil_type_i32, 32, true) ||
        !run_division_case(anvil_type_u64, 64, false) || !run_division_case(anvil_type_i64, 64, true))
        return 1;
    if (!run_fold_case(6.25, true, 2.5) || !run_fold_case(-0.0, true, -0.0) || !run_fold_case(-4.0, false, 0.0) || !run_cold_layout_case())
        return 1;
    static const anvil_arch_t sign_arches[] = {ANVIL_ARCH_X86_64, ANVIL_ARCH_X86, ANVIL_ARCH_ARM64, ANVIL_ARCH_PPC32, ANVIL_ARCH_PPC64,
                                               ANVIL_ARCH_PPC64LE, ANVIL_ARCH_ZARCH, ANVIL_ARCH_S370};
    for (size_t arch = 0; arch < sizeof(sign_arches) / sizeof(sign_arches[0]); arch++) {
        for (size_t index = 0; index < sizeof(sign_cases) / sizeof(sign_cases[0]); index++) {
            if (!run_sign_case(sign_arches[arch], &sign_cases[index]))
                return 1;
        }
    }
    printf("scalar operation regression tests passed\n");
    return 0;
}
