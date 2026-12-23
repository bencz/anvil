/*
 * Regression tests for the SystemZ vector facility (z13): each form the
 * table prints, in the Linux s390x form and in HLASM; the CPU models and
 * targets without it; the vector registers that are FPRs (the allocator's
 * aliases, the saved FPRs, calls); displacements; allocation failures.
 * tests/run_qemu.py --arch=s390x --corpus runs vectorized code under qemu.
 */

#include <anvil/anvil.h>
#include <anvil/anvil_cpu.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_opt.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

static anvil_ctx_t *systemz_ctx(anvil_arch_t arch, anvil_abi_t abi, anvil_cpu_model_t cpu, anvil_fp_format_t format)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    CHECK(ctx != NULL, "a SystemZ context should be created");
    if (!ctx)
        return NULL;
    if (abi != ANVIL_ABI_DEFAULT)
        CHECK(anvil_ctx_set_abi(ctx, abi) == ANVIL_OK, "the ABI should be selectable");
    CHECK(anvil_ctx_set_cpu(ctx, cpu) == ANVIL_OK, "the CPU model should be selectable");
    if (format != ANVIL_FP_UNSPECIFIED)
        CHECK(anvil_ctx_set_fp_format(ctx, format) == ANVIL_OK, "the floating-point format should be selectable");
    return ctx;
}

static anvil_ctx_t *linux_ctx(anvil_cpu_model_t cpu)
{
    return systemz_ctx(ANVIL_ARCH_ZARCH, ANVIL_ABI_SYSV, cpu, ANVIL_FP_UNSPECIFIED);
}

static char *codegen(anvil_module_t *mod)
{
    char *text = NULL;
    size_t len = 0;
    if (anvil_module_codegen(mod, &text, &len) != ANVIL_OK) {
        free(text);
        return NULL;
    }
    return text;
}

typedef enum { LANE_I8, LANE_I16, LANE_I32, LANE_U32, LANE_I64, LANE_U64, LANE_F64 } lane_kind_t;

static anvil_type_t *lane_type(anvil_ctx_t *ctx, lane_kind_t kind)
{
    switch (kind) {
    case LANE_I8:
        return anvil_type_i8(ctx);
    case LANE_I16:
        return anvil_type_i16(ctx);
    case LANE_I32:
        return anvil_type_i32(ctx);
    case LANE_U32:
        return anvil_type_u32(ctx);
    case LANE_I64:
        return anvil_type_i64(ctx);
    case LANE_U64:
        return anvil_type_u64(ctx);
    default:
        return anvil_type_f64(ctx);
    }
}

static anvil_type_t *vector_of(anvil_ctx_t *ctx, lane_kind_t kind)
{
    anvil_type_t *lane = lane_type(ctx, kind);
    return anvil_type_vector(ctx, lane, 16 / lane->size);
}

/* The operation of a case on vectors a, b and c (in[0], in[1], in[2]) and
 * scalar s of the lane type. */
typedef anvil_value_t *(*vector_build_t)(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s);

/* f(out, in, s): *out = build(in[0], in[1], in[2], s). */
static anvil_module_t *vector_module(anvil_ctx_t *ctx, lane_kind_t kind, vector_build_t build)
{
    anvil_module_t *mod = anvil_module_create(ctx, "lanes");
    anvil_type_t *vector = vector_of(ctx, kind), *pointer = anvil_type_ptr(ctx, vector);
    anvil_type_t *params[] = {pointer, pointer, lane_type(ctx, kind)};
    anvil_func_t *fn = anvil_func_create(mod, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *in = anvil_func_get_param(fn, 1), *loaded[3];
    for (int i = 0; i < 3; i++) {
        anvil_value_t *index = anvil_const_i64(ctx, i);
        loaded[i] = anvil_build_load(ctx, vector, anvil_build_gep(ctx, vector, in, &index, 1, "at"), "v");
    }
    anvil_value_t *result = build(ctx, loaded[0], loaded[1], loaded[2], anvil_func_get_param(fn, 2));
    CHECK(result != NULL, "a case's operation should build");
    /* A compare's result is a mask of integer lanes. */
    anvil_value_t *out = result ? anvil_build_bitcast(ctx, anvil_func_get_param(fn, 0), anvil_type_ptr(ctx, result->type), "out") : NULL;
    CHECK(out && anvil_build_store(ctx, result, out), "a case's result should be stored");
    anvil_build_ret_void(ctx);
    return mod;
}

static anvil_value_t *lane_const(anvil_ctx_t *ctx, anvil_type_t *type, int64_t value)
{
    switch (type->size) {
    case 1:
        return anvil_const_i8(ctx, (int8_t)value);
    case 2:
        return anvil_const_i16(ctx, (int16_t)value);
    case 4:
        return anvil_const_i32(ctx, (int32_t)value);
    default:
        return anvil_const_i64(ctx, value);
    }
}

static anvil_value_t *add(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_add(ctx, a, b, "r");
}
static anvil_value_t *sub(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_sub(ctx, a, b, "r");
}
static anvil_value_t *mul(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_mul(ctx, a, b, "r");
}
static anvil_value_t *umulh(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_umulh(ctx, a, b, "r");
}
static anvil_value_t *smulh(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_smulh(ctx, a, b, "r");
}
static anvil_value_t *and_(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_and(ctx, a, b, "r");
}
static anvil_value_t *or_(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_or(ctx, a, b, "r");
}
static anvil_value_t *xor_(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_xor(ctx, a, b, "r");
}
static anvil_value_t *not_(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_not(ctx, a, "r");
}
static anvil_value_t *neg(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_neg(ctx, a, "r");
}
static anvil_value_t *ctlz(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_ctlz(ctx, a, "r");
}
static anvil_value_t *cttz(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_cttz(ctx, a, "r");
}
static anvil_value_t *shl(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_shl(ctx, a, b, "r");
}
static anvil_value_t *shr(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_shr(ctx, a, b, "r");
}
static anvil_value_t *sar(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_sar(ctx, a, b, "r");
}
static anvil_value_t *rotl(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_rotl(ctx, a, b, "r");
}
static anvil_value_t *shl_by_s(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_shl(ctx, a, s, "r");
}
static anvil_value_t *shl_by_3(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_shl(ctx, a, lane_const(ctx, s->type, 3), "r");
}
static anvil_value_t *sar_by_33(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_sar(ctx, a, lane_const(ctx, s->type, 33), "r");
}
static anvil_value_t *rotl_by_s(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_rotl(ctx, a, s, "r");
}
static anvil_value_t *cmp_eq(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_eq(ctx, a, b, "r");
}
static anvil_value_t *cmp_ne(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_ne(ctx, a, b, "r");
}
static anvil_value_t *cmp_gt(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_gt(ctx, a, b, "r");
}
static anvil_value_t *cmp_lt(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_lt(ctx, a, b, "r");
}
static anvil_value_t *cmp_ge(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_ge(ctx, a, b, "r");
}
static anvil_value_t *cmp_le(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_le(ctx, a, b, "r");
}
static anvil_value_t *cmp_ugt(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_ugt(ctx, a, b, "r");
}
static anvil_value_t *cmp_ult(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_ult(ctx, a, b, "r");
}
static anvil_value_t *cmp_uge(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_uge(ctx, a, b, "r");
}
static anvil_value_t *cmp_ule(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_cmp_ule(ctx, a, b, "r");
}
static anvil_value_t *select_lt(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)s;
    return anvil_build_select(ctx, anvil_build_cmp_lt(ctx, a, b, "m"), b, c, "r");
}
static anvil_value_t *splat_s(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    anvil_value_t *lanes = anvil_build_splat(ctx, s, a->type, "k");
    return anvil_type_is_floating(s->type) ? anvil_build_fadd(ctx, a, lanes, "r") : anvil_build_add(ctx, a, lanes, "r");
}
static anvil_value_t *splat_7(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_add(ctx, a, anvil_build_splat(ctx, lane_const(ctx, s->type, 7), a->type, "k"), "r");
}
static anvil_value_t *splat_200(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_add(ctx, a, anvil_build_splat(ctx, lane_const(ctx, s->type, 200), a->type, "k"), "r");
}
static anvil_value_t *splat_100000(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c;
    return anvil_build_add(ctx, a, anvil_build_splat(ctx, lane_const(ctx, s->type, 100000), a->type, "k"), "r");
}
static anvil_value_t *fadd(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_fadd(ctx, a, b, "r");
}
static anvil_value_t *fsub(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_fsub(ctx, a, b, "r");
}
static anvil_value_t *fmul(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_fmul(ctx, a, b, "r");
}
static anvil_value_t *fdiv(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)c, (void)s;
    return anvil_build_fdiv(ctx, a, b, "r");
}
static anvil_value_t *fma_(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)s;
    return anvil_build_fma(ctx, a, b, c, "r");
}
static anvil_value_t *fsqrt(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_fsqrt(ctx, a, "r");
}
static anvil_value_t *fneg(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_fneg(ctx, a, "r");
}
static anvil_value_t *fabs_(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s)
{
    (void)b, (void)c, (void)s;
    return anvil_build_fabs(ctx, a, "r");
}
static anvil_value_t *fcmp_with(anvil_ctx_t *ctx, anvil_fcmp_pred_t pred, anvil_value_t *a, anvil_value_t *b)
{
    return anvil_build_fcmp(ctx, pred, a, b, "r");
}
#define FCMP_CASE(name, pred)                                                                                                  \
    static anvil_value_t *name(anvil_ctx_t *ctx, anvil_value_t *a, anvil_value_t *b, anvil_value_t *c, anvil_value_t *s) \
    {                                                                                                                      \
        (void)c, (void)s;                                                                                                  \
        return fcmp_with(ctx, pred, a, b);                                                                                 \
    }
FCMP_CASE(fcmp_oeq, ANVIL_FCMP_OEQ)
FCMP_CASE(fcmp_ogt, ANVIL_FCMP_OGT)
FCMP_CASE(fcmp_olt, ANVIL_FCMP_OLT)
FCMP_CASE(fcmp_oge, ANVIL_FCMP_OGE)
FCMP_CASE(fcmp_one, ANVIL_FCMP_ONE)
FCMP_CASE(fcmp_ueq, ANVIL_FCMP_UEQ)
FCMP_CASE(fcmp_une, ANVIL_FCMP_UNE)
FCMP_CASE(fcmp_false, ANVIL_FCMP_FALSE)
FCMP_CASE(fcmp_true, ANVIL_FCMP_TRUE)

/* A case's printed statements in the GNU syntax: each needle in order,
 * where A, B and C stand for the vector registers in[0], in[1] and in[2]
 * were loaded into. */
typedef struct {
    const char *what;
    lane_kind_t kind;
    vector_build_t build;
    const char *needles[4];
} vector_case_t;

static const vector_case_t cases[] = {
    {"i32 add", LANE_I32, add, {"\tvaf\t%v*,A,B\n"}},
    {"i8 add", LANE_I8, add, {"\tvab\t%v*,A,B\n"}},
    {"i16 sub", LANE_I16, sub, {"\tvsh\t%v*,A,B\n"}},
    {"i64 add", LANE_I64, add, {"\tvag\t%v*,A,B\n"}},
    {"i8 mul", LANE_I8, mul, {"\tvmlb\t%v*,A,B\n"}},
    {"i16 mul", LANE_I16, mul, {"\tvmlhw\t%v*,A,B\n"}},
    {"i32 mul", LANE_I32, mul, {"\tvmlf\t%v*,A,B\n"}},
    {"i32 umulh", LANE_I32, umulh, {"\tvmlhf\t%v*,A,B\n"}},
    {"i16 smulh", LANE_I16, smulh, {"\tvmhh\t%v*,A,B\n"}},
    {"and", LANE_I32, and_, {"\tvn\t%v*,A,B\n"}},
    {"or", LANE_I64, or_, {"\tvo\t%v*,A,B\n"}},
    {"xor", LANE_I8, xor_, {"\tvx\t%v*,A,B\n"}},
    {"not", LANE_I16, not_, {"\tvno\t%v*,A,A\n"}},
    {"i64 neg", LANE_I64, neg, {"\tvlcg\t%v*,A\n"}},
    {"i32 ctlz", LANE_I32, ctlz, {"\tvclzf\t%v*,A\n"}},
    {"i64 cttz", LANE_I64, cttz, {"\tvctzg\t%v*,A\n"}},
    {"i32 shl by lanes", LANE_I32, shl, {"\tveslvf\t%v*,A,B\n"}},
    {"i64 shr by lanes", LANE_I64, shr, {"\tvesrlvg\t%v*,A,B\n"}},
    {"i16 sar by lanes", LANE_I16, sar, {"\tvesravh\t%v*,A,B\n"}},
    {"i8 rotl by lanes", LANE_I8, rotl, {"\tverllvb\t%v*,A,B\n"}},
    {"i32 shl by a register", LANE_I32, shl_by_s, {"\tveslf\t%v*,A,0(%r"}},
    {"i64 shl by a register", LANE_I64, shl_by_s, {"\tveslg\t%v*,A,0(%r"}},
    {"i16 shl by a constant", LANE_I16, shl_by_3, {"\tveslh\t%v*,A,3\n"}},
    {"i32 sar by a constant past the lane", LANE_I32, sar_by_33, {"\tvesraf\t%v*,A,1\n"}},
    {"i32 rotl by a register", LANE_I32, rotl_by_s, {"\tverllf\t%v*,A,0(%r"}},
    {"i32 ==", LANE_I32, cmp_eq, {"\tvceqf\t%v*,A,B\n"}},
    {"i32 !=", LANE_I32, cmp_ne, {"\tvceqf\t%v*,A,B\n", "\tvno\t"}},
    {"i16 >", LANE_I16, cmp_gt, {"\tvchh\t%v*,A,B\n"}},
    {"i16 <", LANE_I16, cmp_lt, {"\tvchh\t%v*,B,A\n"}},
    {"i8 >=", LANE_I8, cmp_ge, {"\tvchb\t%v*,B,A\n", "\tvno\t"}},
    {"i8 <=", LANE_I8, cmp_le, {"\tvchb\t%v*,A,B\n", "\tvno\t"}},
    {"u64 >", LANE_U64, cmp_ugt, {"\tvchlg\t%v*,A,B\n"}},
    {"u64 <", LANE_U64, cmp_ult, {"\tvchlg\t%v*,B,A\n"}},
    {"u32 >=", LANE_U32, cmp_uge, {"\tvchlf\t%v*,B,A\n", "\tvno\t"}},
    {"u32 <=", LANE_U32, cmp_ule, {"\tvchlf\t%v*,A,B\n", "\tvno\t"}},
    {"select", LANE_I32, select_lt, {"\tvchf\t%v*,B,A\n", "\tvsel\t%v*,B,C,%v"}},
    {"i32 splat of a register", LANE_I32, splat_s, {"\tvlvgf\t%v*,%r", "\tvrepf\t%v"}},
    {"i16 splat of a register", LANE_I16, splat_s, {"\tvlvgh\t%v*,%r", "\tvreph\t%v"}},
    {"i64 splat of a register", LANE_I64, splat_s, {"\tvlvgp\t%v*,%r"}},
    {"i32 splat of a halfword constant", LANE_I32, splat_7, {"\tvrepif\t%v*,7\n"}},
    {"i8 splat of a constant", LANE_I8, splat_200, {"\tvrepib\t%v*,-56\n"}},
    {"i32 splat of a wide constant", LANE_I32, splat_100000, {"\tvlvgf\t%v*,%r", "\tvrepf\t%v"}},
    {"f64 splat of an FPR", LANE_F64, splat_s, {"\tvrepg\t%v*,%v", "\tvfadb\t"}},
    {"fadd", LANE_F64, fadd, {"\tvfadb\t%v*,A,B\n"}},
    {"fsub", LANE_F64, fsub, {"\tvfsdb\t%v*,A,B\n"}},
    {"fmul", LANE_F64, fmul, {"\tvfmdb\t%v*,A,B\n"}},
    {"fdiv", LANE_F64, fdiv, {"\tvfddb\t%v*,A,B\n"}},
    {"fma", LANE_F64, fma_, {"\tvfmadb\t%v*,A,B,C\n"}},
    {"fsqrt", LANE_F64, fsqrt, {"\tvfsqdb\t%v*,A\n"}},
    {"fneg", LANE_F64, fneg, {"\tvflcdb\t%v*,A\n"}},
    {"fabs", LANE_F64, fabs_, {"\tvflpdb\t%v*,A\n"}},
    {"fcmp oeq", LANE_F64, fcmp_oeq, {"\tvfcedb\t%v*,A,B\n"}},
    {"fcmp ogt", LANE_F64, fcmp_ogt, {"\tvfchdb\t%v*,A,B\n"}},
    {"fcmp olt", LANE_F64, fcmp_olt, {"\tvfchdb\t%v*,B,A\n"}},
    {"fcmp oge", LANE_F64, fcmp_oge, {"\tvfchedb\t%v*,A,B\n"}},
    {"fcmp one", LANE_F64, fcmp_one, {"\tvfchdb\t%v0,", "\tvfchdb\t%v", "\tvo\t"}},
    {"fcmp ueq", LANE_F64, fcmp_ueq, {"\tvfchdb\t%v0,", "\tvo\t", "\tvno\t"}},
    {"fcmp une", LANE_F64, fcmp_une, {"\tvfcedb\t%v*,A,B\n", "\tvno\t"}},
    {"fcmp false", LANE_F64, fcmp_false, {"\tvgbm\t%v*,0\n"}},
    {"fcmp true", LANE_F64, fcmp_true, {"\tvgbm\t%v*,65535\n"}},
};

/* The register "vl %vN,<displacement>(" loads into, or -1. */
static int loaded_register(const char *text, int displacement)
{
    for (const char *line = strstr(text, "\tvl\t"); line; line = strstr(line + 1, "\tvl\t")) {
        int reg, disp;
        if (sscanf(line, "\tvl\t%%v%d,%d(", &reg, &disp) == 2 && disp == displacement)
            return reg;
    }
    return -1;
}

/* The needle with A, B and C replaced by registers, and "%v*" matching
 * any vector register (it ends the copy: the rest is matched after it). */
static bool contains_from(const char **at, const char *needle, const int *registers)
{
    char expanded[96];
    size_t length = 0;
    const char *rest = NULL;
    for (const char *p = needle; *p && length + 8 < sizeof(expanded); p++) {
        if (*p == 'A' || *p == 'B' || *p == 'C') {
            length += (size_t)snprintf(expanded + length, sizeof(expanded) - length, "%%v%d", registers[*p - 'A']);
        } else if (!strncmp(p, "%v*", 3)) {
            rest = p + 3;
            expanded[length++] = '%';
            expanded[length++] = 'v';
            break;
        } else {
            expanded[length++] = *p;
        }
    }
    expanded[length] = '\0';
    for (const char *found = strstr(*at, expanded); found; found = strstr(found + 1, expanded)) {
        const char *after = found + length;
        if (rest) {
            while (*after >= '0' && *after <= '9')
                after++;
            char tail[96];
            size_t tail_length = 0;
            for (const char *p = rest; *p && tail_length + 8 < sizeof(tail); p++) {
                if (*p == 'A' || *p == 'B' || *p == 'C')
                    tail_length += (size_t)snprintf(tail + tail_length, sizeof(tail) - tail_length, "%%v%d", registers[*p - 'A']);
                else
                    tail[tail_length++] = *p;
            }
            tail[tail_length] = '\0';
            if (strncmp(after, tail, tail_length) != 0)
                continue;
            after += tail_length;
        }
        *at = after;
        return true;
    }
    return false;
}

static void test_forms_on_z13(void)
{
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        const vector_case_t *test = &cases[i];
        anvil_ctx_t *ctx = linux_ctx(ANVIL_CPU_ZARCH_Z13);
        if (!ctx)
            return;
        anvil_module_t *mod = vector_module(ctx, test->kind, test->build);
        char *text = codegen(mod);
        char message[160];
        snprintf(message, sizeof(message), "z13 prints %s", test->what);
        CHECK(text != NULL, message);
        int registers[3] = {-1, -1, -1};
        for (int operand = 0; text && operand < 3; operand++)
            registers[operand] = loaded_register(text, operand * 16);
        const char *at = text;
        for (size_t n = 0; text && n < sizeof(test->needles) / sizeof(test->needles[0]) && test->needles[n]; n++) {
            if (!contains_from(&at, test->needles[n], registers)) {
                CHECK(false, message);
                fprintf(stderr, "  missing %s (a=%%v%d b=%%v%d c=%%v%d)\n%s\n", test->needles[n], registers[0], registers[1], registers[2], text);
                break;
            }
        }
        free(text);
        anvil_module_destroy(mod);

        /* zEC12 lacks the facility: the vectors have no register. */
        anvil_ctx_t *older = linux_ctx(ANVIL_CPU_ZARCH_ZEC12);
        if (older) {
            mod = vector_module(older, test->kind, test->build);
            text = codegen(mod);
            snprintf(message, sizeof(message), "zEC12 has no form for %s", test->what);
            CHECK(text == NULL, message);
            free(text);
            anvil_module_destroy(mod);
            anvil_ctx_destroy(older);
        }
        anvil_ctx_destroy(ctx);
    }
}

/* The cost hook answers by the CPU, the target and the FP format. */
static void test_pricing(void)
{
    anvil_ctx_t *z13 = linux_ctx(ANVIL_CPU_ZARCH_Z13), *zec12 = linux_ctx(ANVIL_CPU_ZARCH_ZEC12);
    anvil_ctx_t *esa = systemz_ctx(ANVIL_ARCH_S390, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
    anvil_ctx_t *hfp = systemz_ctx(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13, ANVIL_FP_HFP);
    if (!z13 || !zec12 || !esa || !hfp)
        return;
    anvil_type_t *i32x4 = vector_of(z13, LANE_I32), *i64x2 = vector_of(z13, LANE_I64), *f64x2 = vector_of(z13, LANE_F64);
    anvil_type_t *f32x4 = anvil_type_vector(z13, anvil_type_f32(z13), 4);
    CHECK(anvil_vector_preferred_bytes(z13, anvil_type_i32(z13)) == 16, "z13 prefers 16-byte vectors");
    CHECK(anvil_vector_preferred_bytes(zec12, anvil_type_i32(zec12)) == 0, "zEC12 has no vectors");
    CHECK(anvil_vector_operation_cost(z13, ANVIL_OP_ADD, i32x4) != 0 && anvil_vector_operation_cost(zec12, ANVIL_OP_ADD, vector_of(zec12, LANE_I32)) == 0,
          "lane adds need the vector facility");
    CHECK(anvil_vector_operation_cost(z13, ANVIL_OP_MUL, i64x2) == 0, "no doubleword lane multiply");
    CHECK(anvil_vector_operation_cost(z13, ANVIL_OP_FADD, f64x2) != 0, "z13 adds BFP doublewords");
    CHECK(anvil_vector_operation_cost(z13, ANVIL_OP_FADD, f32x4) == 0 && anvil_vector_operation_cost(z13, ANVIL_OP_LOAD, f32x4) != 0,
          "single-precision lanes are only moved on z13");

    anvil_type_t *esa_i64x2 = vector_of(esa, LANE_I64);
    CHECK(anvil_vector_operation_cost(esa, ANVIL_OP_ADD, esa_i64x2) != 0, "a 31-bit target on a z13 adds doubleword lanes");
    CHECK(anvil_vector_operation_cost(esa, ANVIL_OP_SPLAT, esa_i64x2) == 0, "a 31-bit target broadcasts no doubleword register");
    CHECK(anvil_vector_shape_cost(esa, ANVIL_OP_SHL, esa_i64x2, ANVIL_VECTOR_SHAPE_UNIFORM) == 0 &&
              anvil_vector_shape_cost(z13, ANVIL_OP_SHL, i64x2, ANVIL_VECTOR_SHAPE_UNIFORM) != 0,
          "a doubleword lanes' common count needs a 64-bit register");

    anvil_type_t *hfp_f64x2 = vector_of(hfp, LANE_F64);
    CHECK(anvil_vector_operation_cost(hfp, ANVIL_OP_FADD, hfp_f64x2) == 0, "HFP values have no vector arithmetic");
    CHECK(anvil_vector_operation_cost(hfp, ANVIL_OP_LOAD, hfp_f64x2) != 0 && anvil_vector_operation_cost(hfp, ANVIL_OP_SPLAT, hfp_f64x2) != 0 &&
              anvil_vector_operation_cost(hfp, ANVIL_OP_ADD, vector_of(hfp, LANE_I32)) != 0,
          "HFP values move through vectors, integer lanes compute");
    anvil_ctx_destroy(z13);
    anvil_ctx_destroy(zec12);
    anvil_ctx_destroy(esa);
    anvil_ctx_destroy(hfp);
}

/* HLASM names the vector registers through equates of its own, in the
 * z/Architecture and the S/390 targets. */
static void test_hlasm_forms(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_ZARCH, ANVIL_ARCH_S390};
    for (size_t i = 0; i < sizeof(arches) / sizeof(arches[0]); i++) {
        anvil_ctx_t *ctx = systemz_ctx(arches[i], ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = vector_module(ctx, LANE_U32, cmp_ult);
        char *text = codegen(mod);
        CHECK(text && strstr(text, "V31      EQU   31\n") && strstr(text, "         VL    V") && strstr(text, "         VCHLF V") &&
                  strstr(text, "         VST   V"),
              "HLASM prints the vector forms and equates V0-V31");
        if (failures && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* d[i] = a[i] * 3 + 1 over i32: vectorized on a z13, scalar before. */
static anvil_module_t *loop_module(anvil_ctx_t *ctx)
{
    anvil_module_t *mod = anvil_module_create(ctx, "loop");
    anvil_type_t *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx), *pointer = anvil_type_ptr(ctx, i32);
    anvil_type_t *params[] = {pointer, pointer, i64};
    anvil_func_t *fn = anvil_func_create(mod, "scale", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);

    anvil_block_t *entry = anvil_func_get_entry(fn), *header = anvil_block_create(fn, "header"), *body = anvil_block_create(fn, "body");
    anvil_block_t *exit = anvil_block_create(fn, "exit");
    anvil_set_insert_point(ctx, entry);
    anvil_build_br(ctx, header);
    anvil_set_insert_point(ctx, header);
    anvil_value_t *index = anvil_build_phi(ctx, i64, "i");
    anvil_build_br_cond(ctx, anvil_build_cmp_lt(ctx, index, anvil_func_get_param(fn, 2), "more"), body, exit);
    anvil_set_insert_point(ctx, body);
    anvil_value_t *lane = anvil_build_load(ctx, i32, anvil_build_gep(ctx, i32, anvil_func_get_param(fn, 1), &index, 1, "from"), "x");
    anvil_value_t *scaled = anvil_build_add(ctx, anvil_build_mul(ctx, lane, anvil_const_i32(ctx, 3), "m"), anvil_const_i32(ctx, 1), "y");
    anvil_build_store(ctx, scaled, anvil_build_gep(ctx, i32, anvil_func_get_param(fn, 0), &index, 1, "to"));
    anvil_value_t *next = anvil_build_add(ctx, index, anvil_const_i64(ctx, 1), "next");
    anvil_build_br(ctx, header);
    anvil_phi_add_incoming(index, anvil_const_i64(ctx, 0), entry);
    anvil_phi_add_incoming(index, next, body);
    anvil_set_insert_point(ctx, exit);
    anvil_build_ret_void(ctx);
    return mod;
}

static void test_loops_vectorize_by_model(void)
{
    static const struct {
        anvil_cpu_model_t cpu;
        bool vectors;
    } models[] = {{ANVIL_CPU_ZARCH_Z10, false}, {ANVIL_CPU_ZARCH_ZEC12, false}, {ANVIL_CPU_ZARCH_Z13, true}, {ANVIL_CPU_ZARCH_Z15, true}};
    for (size_t i = 0; i < sizeof(models) / sizeof(models[0]); i++) {
        anvil_ctx_t *ctx = linux_ctx(models[i].cpu);
        if (!ctx)
            return;
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *mod = loop_module(ctx);
        char *text = codegen(mod);
        CHECK(text != NULL, "the loop should compile");
        if (text) {
            bool vectorized = strstr(text, "\tvmlf\t") && strstr(text, "\tvaf\t") && strstr(text, "\tvrepif\t");
            CHECK(vectorized == models[i].vectors && (models[i].vectors || !strstr(text, "%v")), "the loop is vectorized exactly with the vector facility");
            if (vectorized != models[i].vectors)
                fprintf(stderr, "%s\n", text);
        }
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* g(); keeps a vector across a call: no vector register survives one whole
 * (Linux keeps F8-F15 only, MVS no FP register), so it is stored first. */
static void test_vectors_across_calls(void)
{
    static const anvil_abi_t abis[] = {ANVIL_ABI_SYSV, ANVIL_ABI_DEFAULT};
    for (size_t i = 0; i < sizeof(abis) / sizeof(abis[0]); i++) {
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, abis[i], ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
        anvil_module_t *mod = anvil_module_create(ctx, "keep");
        anvil_type_t *vector = vector_of(ctx, LANE_I32), *pointer = anvil_type_ptr(ctx, vector), *params[] = {pointer, pointer};
        anvil_func_t *g = anvil_func_declare(mod, "g", anvil_type_func(ctx, anvil_type_void(ctx), NULL, 0, false));
        anvil_func_t *fn = anvil_func_create(mod, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
        anvil_value_t *value = anvil_build_load(ctx, vector, anvil_func_get_param(fn, 0), "v");
        CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(g), NULL, 0, NULL, NULL), "the call should build");
        anvil_build_store(ctx, anvil_build_add(ctx, value, value, "twice"), anvil_func_get_param(fn, 1));
        anvil_build_ret_void(ctx);
        char *text = codegen(mod);
        const char *call = text ? strstr(text, abis[i] == ANVIL_ABI_SYSV ? "\tbrasl\t" : "BALR") : NULL;
        const char *spill = text ? strstr(text, abis[i] == ANVIL_ABI_SYSV ? "\tvst\t" : " VST ") : NULL;
        const char *reload = call ? strstr(call, abis[i] == ANVIL_ABI_SYSV ? "\tvl\t" : " VL ") : NULL;
        CHECK(call && spill && spill < call && reload, "a vector live across a call is stored before it and loaded after");
        if (!(call && spill && spill < call && reload) && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* `live` vectors loaded before any is stored: past V16-V29 they take V1
 * up, the FPRs F1 up, so the Linux form saves F8 and up when it uses V8;
 * doubles live across them stay in FPRs the vectors do not hold. */
enum { PRESSURE_VECTORS = 24, PRESSURE_DOUBLES = 6 };

static anvil_module_t *pressure_module(anvil_ctx_t *ctx)
{
    anvil_module_t *mod = anvil_module_create(ctx, "pressure");
    anvil_type_t *vector = vector_of(ctx, LANE_F64), *f64 = anvil_type_f64(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *doubles = anvil_type_ptr(ctx, f64);
    anvil_type_t *params[] = {pointer, pointer, doubles};
    anvil_func_t *fn = anvil_func_create(mod, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 3, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *scalars[PRESSURE_DOUBLES], *values[PRESSURE_VECTORS];
    for (int i = 0; i < PRESSURE_DOUBLES; i++) {
        anvil_value_t *index = anvil_const_i64(ctx, i);
        scalars[i] = anvil_build_load(ctx, f64, anvil_build_gep(ctx, f64, anvil_func_get_param(fn, 2), &index, 1, "at"), "d");
    }
    for (int i = 0; i < PRESSURE_VECTORS; i++) {
        anvil_value_t *index = anvil_const_i64(ctx, i);
        values[i] = anvil_build_load(ctx, vector, anvil_build_gep(ctx, vector, anvil_func_get_param(fn, 0), &index, 1, "at"), "v");
    }
    for (int i = 0; i < PRESSURE_VECTORS; i++) {
        anvil_value_t *index = anvil_const_i64(ctx, i);
        anvil_value_t *sum = anvil_build_fadd(ctx, values[i], values[PRESSURE_VECTORS - 1 - i], "s");
        anvil_build_store(ctx, sum, anvil_build_gep(ctx, vector, anvil_func_get_param(fn, 1), &index, 1, "to"));
    }
    anvil_value_t *total = scalars[0];
    for (int i = 1; i < PRESSURE_DOUBLES; i++)
        total = anvil_build_fmul(ctx, total, scalars[i], "p");
    anvil_build_store(ctx, total, anvil_func_get_param(fn, 2));
    anvil_build_ret_void(ctx);
    return mod;
}

static void test_vectors_share_the_fprs(void)
{
    anvil_ctx_t *ctx = linux_ctx(ANVIL_CPU_ZARCH_Z13);
    if (!ctx)
        return;
    anvil_module_t *mod = pressure_module(ctx);
    char *text = codegen(mod);
    CHECK(text && strstr(text, "%v8") && strstr(text, "\tstd\t%f8,") && strstr(text, "\tld\t%f8,"),
          "a vector in V8 makes the Linux form save and restore F8");
    CHECK(text && !strstr(text, "%v14,") && !strstr(text, "%v15,") && !strstr(text, "%v0,"),
          "V14 and V15 (the FPR spill scratch) and V0 (the printer's) hold no vector");
    if (failures && text)
        fprintf(stderr, "%s\n", text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);

    ctx = systemz_ctx(ANVIL_ARCH_ZARCH, ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
    if (!ctx)
        return;
    mod = pressure_module(ctx);
    text = codegen(mod);
    CHECK(text && strstr(text, " V8,") && !strstr(text, "STD   F8,"), "MVS uses V8 and saves no FPR");
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* VL and VST reach 4095 bytes past their base; past it the address is
 * formed first, even where the long-displacement facility serves scalars. */
static anvil_module_t *displaced_module(anvil_ctx_t *ctx, int64_t offset)
{
    anvil_module_t *mod = anvil_module_create(ctx, "far");
    anvil_type_t *vector = vector_of(ctx, LANE_I32), *i8 = anvil_type_i8(ctx), *pointer = anvil_type_ptr(ctx, i8);
    anvil_type_t *params[] = {pointer};
    anvil_func_t *fn = anvil_func_create(mod, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 1, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *index = anvil_const_i64(ctx, offset);
    anvil_value_t *bytes = anvil_build_gep(ctx, i8, anvil_func_get_param(fn, 0), &index, 1, "at");
    anvil_value_t *address = anvil_build_bitcast(ctx, bytes, anvil_type_ptr(ctx, vector), "vectors");
    anvil_value_t *value = anvil_build_load(ctx, vector, address, "v");
    CHECK(anvil_build_store(ctx, anvil_build_add(ctx, value, value, "twice"), address), "the store should build");
    anvil_build_ret_void(ctx);
    return mod;
}

static void test_vector_displacements(void)
{
    anvil_ctx_t *ctx = linux_ctx(ANVIL_CPU_ZARCH_Z13);
    if (!ctx)
        return;
    anvil_ctx_set_opt_level(ctx, ANVIL_OPT_STANDARD);
    anvil_module_t *mod = displaced_module(ctx, 4080);
    char *text = codegen(mod);
    CHECK(text && strstr(text, "\tvl\t%v") && strstr(text, ",4080(%r2)") , "a vector access reaches 4080 bytes");
    free(text);
    anvil_module_destroy(mod);
    mod = displaced_module(ctx, 5000);
    text = codegen(mod);
    CHECK(text && strstr(text, "\tvl\t%v") && !strstr(text, ",5000(%r"), "past 4095 bytes a vector access takes its address in a register");
    if (text && strstr(text, ",5000(%r"))
        fprintf(stderr, "%s\n", text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* f(in, out, sink, x, y): more vectors live than the pool holds, between
 * the arrival of two doubles in F0 and F2 and their product; with
 * `frame_bytes`, a local array of that size stored to (a frame past the
 * 12-bit displacements). */
enum { SPILL_VECTORS = 34, FAR_FRAME_BYTES = 8192 };

static anvil_module_t *spill_module(anvil_ctx_t *ctx, size_t frame_bytes)
{
    anvil_module_t *mod = anvil_module_create(ctx, "spill");
    anvil_type_t *vector = vector_of(ctx, LANE_F64), *f64 = anvil_type_f64(ctx);
    anvil_type_t *pointer = anvil_type_ptr(ctx, vector), *doubles = anvil_type_ptr(ctx, f64);
    anvil_type_t *params[] = {pointer, pointer, doubles, f64, f64};
    anvil_func_t *fn = anvil_func_create(mod, "f", anvil_type_func(ctx, anvil_type_void(ctx), params, 5, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *local = NULL;
    if (frame_bytes) {
        local = anvil_build_alloca(ctx, anvil_type_array(ctx, f64, frame_bytes / sizeof(double)), "local");
        anvil_build_store(ctx, anvil_func_get_param(fn, 3), anvil_build_bitcast(ctx, local, doubles, "first"));
    }
    anvil_value_t *values[SPILL_VECTORS];
    for (int i = 0; i < SPILL_VECTORS; i++) {
        anvil_value_t *index = anvil_const_i64(ctx, i);
        values[i] = anvil_build_load(ctx, vector, anvil_build_gep(ctx, vector, anvil_func_get_param(fn, 0), &index, 1, "at"), "v");
    }
    for (int i = 0; i < SPILL_VECTORS; i++) {
        anvil_value_t *index = anvil_const_i64(ctx, i);
        anvil_value_t *sum = anvil_build_fadd(ctx, values[i], values[SPILL_VECTORS - 1 - i], "s");
        anvil_build_store(ctx, sum, anvil_build_gep(ctx, vector, anvil_func_get_param(fn, 1), &index, 1, "to"));
    }
    anvil_value_t *product = anvil_build_fmul(ctx, anvil_func_get_param(fn, 3), anvil_func_get_param(fn, 4), "p");
    if (local)
        product = anvil_build_fadd(ctx, product, anvil_build_load(ctx, f64, anvil_build_bitcast(ctx, local, doubles, "first"), "kept"), "q");
    anvil_build_store(ctx, product, anvil_func_get_param(fn, 2));
    anvil_build_ret_void(ctx);
    return mod;
}

/* The FPR numbers of the first `mdbr`'s operands. */
static bool product_registers(const char *text, int *left, int *right)
{
    const char *at = text ? strstr(text, "\tmdbr\t%f") : NULL;
    return at && sscanf(at, "\tmdbr\t%%f%d,%%f%d", left, right) == 2;
}

static void test_doubles_live_across_vectors(void)
{
    anvil_ctx_t *ctx = linux_ctx(ANVIL_CPU_ZARCH_Z13);
    if (!ctx)
        return;
    anvil_module_t *mod = spill_module(ctx, 0);
    char *text = codegen(mod);
    int left = -1, right = -1;
    CHECK(product_registers(text, &left, &right), "the two doubles are multiplied in FPRs");
    char name[16];
    bool shared = false;
    for (int i = 0; i < 2 && text; i++) {
        snprintf(name, sizeof(name), "%%v%d,", i ? right : left);
        shared |= strstr(text, name) != NULL;
        snprintf(name, sizeof(name), "%%v%d\n", i ? right : left);
        shared |= strstr(text, name) != NULL;
    }
    CHECK(text && !shared, "no vector lives in an FPR that holds an incoming double");
    CHECK(text && strstr(text, "\tvst\t%v3") && strstr(text, "(%r15)"), "the vectors past the pool spill to 16-byte slots");
    if (failures && text)
        fprintf(stderr, "%s\n", text);
    free(text);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

static void test_spills_past_short_displacements(void)
{
    static const anvil_abi_t abis[] = {ANVIL_ABI_SYSV, ANVIL_ABI_DEFAULT};
    static const char *const forms[][2] = {{"\tvst\t%v", ",0(%r14)"}, {"         VST   V", ",0(,R14)"}};
    for (size_t i = 0; i < sizeof(abis) / sizeof(abis[0]); i++) {
        anvil_ctx_t *ctx = systemz_ctx(ANVIL_ARCH_ZARCH, abis[i], ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = spill_module(ctx, FAR_FRAME_BYTES);
        char *text = codegen(mod);
        const char *spill = text ? strstr(text, forms[i][0]) : NULL;
        bool far = false;
        while (spill && !far) {
            const char *end = strchr(spill, '\n');
            const char *base = strstr(spill, forms[i][1]);
            far = base && (!end || base < end);
            spill = strstr(spill + 1, forms[i][0]);
        }
        CHECK(far, "a vector spill slot past 4095 bytes is addressed through R14");
        if (failures && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

/* HLASM spellings of the forms with a general-register operand: a common
 * shift count's base register, a broadcast of a register (VLVG then VREP),
 * on z/Architecture and on the 31-bit target. */
static void test_hlasm_register_operands(void)
{
    static const anvil_arch_t arches[] = {ANVIL_ARCH_ZARCH, ANVIL_ARCH_S390};
    for (size_t i = 0; i < sizeof(arches) / sizeof(arches[0]); i++) {
        anvil_ctx_t *ctx = systemz_ctx(arches[i], ANVIL_ABI_DEFAULT, ANVIL_CPU_ZARCH_Z13, ANVIL_FP_UNSPECIFIED);
        if (!ctx)
            return;
        anvil_module_t *mod = vector_module(ctx, LANE_I32, shl_by_s);
        char *text = codegen(mod);
        CHECK(text && strstr(text, "         VESLF V") && strstr(text, ",0(R"), "HLASM shifts by a register's count as 0(Rn)");
        free(text);
        anvil_module_destroy(mod);
        mod = vector_module(ctx, LANE_I32, splat_s);
        text = codegen(mod);
        CHECK(text && strstr(text, "         VLVGF V") && strstr(text, "         VREPF V"), "HLASM broadcasts a register with VLVGF and VREPF");
        if (failures && text)
            fprintf(stderr, "%s\n", text);
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
}

static void test_allocation_failures(void)
{
    enum { SWEEP_LIMIT = 200000 };
    anvil_ctx_t *ctx = linux_ctx(ANVIL_CPU_ZARCH_Z13);
    if (!ctx)
        return;
    anvil_module_t *mod = pressure_module(ctx);
    char *reference = codegen(mod);
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
    CHECK(reference != NULL, "the sweep's module should emit");
    bool succeeded = false;
    for (size_t fail_after = 0; reference && !succeeded && fail_after < SWEEP_LIMIT; fail_after++) {
        ctx = linux_ctx(ANVIL_CPU_ZARCH_Z13);
        if (!ctx)
            break;
        mod = pressure_module(ctx);
        char *text = NULL;
        size_t len = 0;
        anvil_test_fail_alloc_after(ctx, fail_after);
        anvil_error_t result = anvil_module_codegen(mod, &text, &len);
        anvil_test_disable_alloc_fail(ctx);
        if (result == ANVIL_OK) {
            succeeded = true;
            CHECK(text && !strcmp(text, reference), "after the failures, the text is an unbroken run's");
        } else {
            CHECK(!text, "a failed allocation leaves no text");
        }
        free(text);
        anvil_module_destroy(mod);
        anvil_ctx_destroy(ctx);
    }
    CHECK(succeeded, "the allocation sweep reaches a successful run");
    free(reference);
}

int main(void)
{
    test_forms_on_z13();
    test_pricing();
    test_hlasm_forms();
    test_loops_vectorize_by_model();
    test_vectors_across_calls();
    test_vectors_share_the_fprs();
    test_vector_displacements();
    test_doubles_live_across_vectors();
    test_spills_past_short_displacements();
    test_hlasm_register_operands();
    test_allocation_failures();
    if (failures) {
        fprintf(stderr, "%d SystemZ vector regression checks failed\n", failures);
        return 1;
    }
    printf("SystemZ vector regression checks passed\n");
    return 0;
}
