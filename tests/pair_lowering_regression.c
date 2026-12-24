/* 64-bit values on targets with 32-bit general registers travel as word
 * pairs, lowered by one shared implementation (backend/common/ir_lower_pair.c)
 * on i386, 32-bit PowerPC, S/390 and the m68k:
 *   - a truncation to i1 keeps only the low bit (an AND with 1);
 *   - a load at a constant offset takes the offset as both words'
 *     displacements, SystemZ included;
 *   - a select picks each word with the target's SELECT where the CPU
 *     selects in a register (CMOVcc), and branches where it does not (i486);
 *   - a 32-bit value shifted by a 64-bit count shifts by the count's low
 *     word, the count a variable or a constant;
 *   - a 32-bit value sign-extended to a pair copies its low word, also when
 *     making the pair grows the function's vreg table (the extension read
 *     the source's width through a pointer into the table it reallocated);
 *   - lanes shifted by one 64-bit count shift by the count's low word
 *     (i386 SSE2 psllq/psrlq, executed), and a 32-bit value rotated by a
 *     64-bit count rotates by it, wherever the target prices the rotate
 *     (executed on i386);
 *   - a double bitcast to a pair, and back, goes through one frame object:
 *     one 64-bit floating access and two word accesses at 0 and 4, on every
 *     pair target whose doubles live in floating registers (S/370 and
 *     S/370-XA included);
 *   - a float result of a ColdFire function moves to and from d0 with a
 *     BITCAST (fmove.s), without a frame object. */
#include "anvil/anvil_internal.h"
#include "anvil/anvil_x86_mir.h"
#include "anvil/anvil_ppc_mir.h"
#include "anvil/anvil_mainframe_mir.h"
#include "anvil/anvil_opt.h"
#include "platform/host.h"
#include "anvil/anvil_m68k_mir.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond, msg)                         \
    do {                                         \
        if (!(cond)) {                           \
            fprintf(stderr, "[FAIL] %s\n", msg); \
            failures++;                          \
        }                                        \
    } while (0)

typedef struct {
    anvil_arch_t arch;
    anvil_cpu_model_t cpu;
    const char *name;
    bool selects_in_register;
} target_t;

static const target_t targets[] = {
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "pentium4", true},
    {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "i486", false},
    {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, "ppc32", true},
    {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, "s390", true},
    {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68020, "m68k", false},
};

static anvil_mir_func_t *lower(anvil_arch_t arch, anvil_func_t *func)
{
    switch (arch) {
    case ANVIL_ARCH_X86:
        return anvil_x86_lower_func_to_mir(func);
    case ANVIL_ARCH_PPC32:
        return anvil_ppc_lower_func_to_mir(func, ANVIL_PPC_VARIANT_PPC32);
    case ANVIL_ARCH_S370:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_S370);
    case ANVIL_ARCH_S370_XA:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_S370_XA);
    case ANVIL_ARCH_S390:
        return anvil_mainframe_lower_func_to_mir(func, ANVIL_MAINFRAME_VARIANT_S390);
    case ANVIL_ARCH_M68K:
        return anvil_m68k_lower_func_to_mir(func);
    default:
        return NULL;
    }
}

static size_t count_op(const anvil_mir_func_t *mir, anvil_mir_opcode_t op, bool with_imm, int64_t imm)
{
    size_t count = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (anvil_mir_get_instr_info(mir, i, &info) && info.op == op && (!with_imm || (info.has_imm && info.imm == imm)))
            count++;
    }
    return count;
}

/* LOADs (their result) or STOREs (their value) of a vreg of `reg_class` and
 * `bits` at displacement `displacement`. */
static size_t count_access(const anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_mir_reg_class_t reg_class, uint16_t bits, int64_t displacement)
{
    size_t count = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info) || info.op != op || (info.has_imm ? info.imm : 0) != displacement)
            continue;
        anvil_mir_vreg_t value = op == ANVIL_MIR_OP_LOAD ? info.def : anvil_mir_get_instr_use(mir, i, 0);
        const anvil_mir_vreg_info_t *vreg = anvil_mir_get_vreg_info(mir, value);
        if (vreg && vreg->reg_class == reg_class && vreg->size_bits == bits)
            count++;
    }
    return count;
}

static anvil_func_t *new_func(anvil_module_t *module, const char *name, anvil_type_t *ret, anvil_type_t **params, size_t num_params)
{
    anvil_ctx_t *ctx = module->ctx;
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, ret, params, num_params, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, func->entry);
    return func;
}

static void test_target(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "pairs");
    anvil_type_t *i1 = anvil_type_i1(ctx), *i32 = anvil_type_i32(ctx), *i64 = anvil_type_i64(ctx);
    anvil_type_t *ptr = anvil_type_ptr(ctx, i64);
    char message[160];

    /* low(a) = zext(trunc a to i1) */
    anvil_type_t *one_i64[] = {i64};
    anvil_func_t *low = new_func(module, "low", i32, one_i64, 1);
    anvil_build_ret(ctx, anvil_build_zext(ctx, anvil_build_trunc(ctx, anvil_func_get_param(low, 0), i1, "bit"), i32, "wide"));
    anvil_mir_func_t *mir = lower(target->arch, low);
    snprintf(message, sizeof(message), "%s: a truncation of a pair to i1 masks the low bit", target->name);
    CHECK(mir && count_op(mir, ANVIL_MIR_OP_AND, false, 0) >= 1, message);
    anvil_mir_func_destroy(mir);

    /* second(p) = p[1] */
    anvil_type_t *one_ptr[] = {ptr};
    anvil_func_t *second = new_func(module, "second", i64, one_ptr, 1);
    anvil_value_t *index[] = {anvil_const_i32(ctx, 1)};
    anvil_value_t *address = anvil_build_gep(ctx, i64, anvil_func_get_param(second, 0), index, 1, "address");
    anvil_build_ret(ctx, anvil_build_load(ctx, i64, address, "value"));
    mir = lower(target->arch, second);
    snprintf(message, sizeof(message), "%s: a pair load at offset 8 reads displacements 8 and 12 with no address add", target->name);
    CHECK(mir && count_op(mir, ANVIL_MIR_OP_LOAD, true, 8) == 1 && count_op(mir, ANVIL_MIR_OP_LOAD, true, 12) == 1 && count_op(mir, ANVIL_MIR_OP_ADD, false, 0) == 0,
          message);
    anvil_mir_func_destroy(mir);

    /* pick(c, a, b) = c ? a : b */
    anvil_type_t *pick_params[] = {i1, i64, i64};
    anvil_func_t *pick = new_func(module, "pick", i64, pick_params, 3);
    anvil_build_ret(ctx, anvil_build_select(ctx, anvil_func_get_param(pick, 0), anvil_func_get_param(pick, 1), anvil_func_get_param(pick, 2), "picked"));
    mir = lower(target->arch, pick);
    size_t selects = mir ? count_op(mir, ANVIL_MIR_OP_SELECT, false, 0) : 0;
    size_t branches = mir ? count_op(mir, ANVIL_MIR_OP_BR_COND, false, 0) : 0;
    snprintf(message, sizeof(message), "%s: a pair select %s (%zu selects, %zu branches)", target->name,
             target->selects_in_register ? "selects each word" : "branches", selects, branches);
    CHECK(mir && (target->selects_in_register ? selects == 2 && branches == 0 : selects == 0 && branches == 1), message);
    anvil_mir_func_destroy(mir);

    /* shift(x, n) = x << n, then x << 3, the counts 64-bit */
    anvil_type_t *shift_params[] = {i32, i64};
    anvil_func_t *shift = new_func(module, "shift", i32, shift_params, 2);
    anvil_value_t *shifted = anvil_build_shl(ctx, anvil_func_get_param(shift, 0), anvil_func_get_param(shift, 1), "by_count");
    anvil_build_ret(ctx, anvil_build_shl(ctx, shifted, anvil_const_i64(ctx, 3), "by_three"));
    mir = lower(target->arch, shift);
    snprintf(message, sizeof(message), "%s: a 32-bit value shifts by a 64-bit count", target->name);
    CHECK(mir && count_op(mir, ANVIL_MIR_OP_SHL, false, 0) == 2, message);
    anvil_mir_func_destroy(mir);

    /* widen_N(a) = sext(a) + sext(a + 1 + ... + 1), N additions: a's
     * extension comes at every vreg count past several table growths. */
    anvil_type_t *one_i32[] = {i32};
    size_t extensions = 0, unverified = 0;
    for (int adds = 0; adds < 300; adds++) {
        char name[32];
        snprintf(name, sizeof(name), "widen_%d", adds);
        anvil_func_t *widen = new_func(module, name, i64, one_i32, 1);
        anvil_value_t *a = anvil_func_get_param(widen, 0);
        anvil_value_t *sum = a;
        for (int i = 0; i < adds; i++)
            sum = anvil_build_add(ctx, sum, anvil_const_i32(ctx, 1), "sum");
        anvil_value_t *wide_a = anvil_build_sext(ctx, a, i64, "wide_a");
        anvil_build_ret(ctx, anvil_build_add(ctx, wide_a, anvil_build_sext(ctx, sum, i64, "wide_sum"), "total"));
        mir = lower(target->arch, widen);
        char error[160];
        if (!mir || !anvil_mir_verify(mir, error, sizeof(error)))
            unverified++;
        else
            extensions += count_op(mir, ANVIL_MIR_OP_SEXT, false, 0);
        anvil_mir_func_destroy(mir);
    }
    snprintf(message, sizeof(message), "%s: a 32-bit value sign-extends to a pair by a copy (%zu extensions, %zu unverified)", target->name,
             extensions, unverified);
    CHECK(extensions == 0 && unverified == 0, message);

    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

static const char lane_shift_driver[] =
    "#include <stdint.h>\n"
    "#include <stdio.h>\n"
    "extern void shift_left(uint64_t *, uint64_t), shift_right(uint64_t *, uint64_t);\n"
    "int main(void) {\n"
    "    static const uint64_t counts[] = {0, 1, 13, 32, 63};\n"
    "    for (unsigned c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {\n"
    "        uint64_t __attribute__((aligned(16))) l[2] = {0x8123456789abcdefull, 3}, r[2] = {0x8123456789abcdefull, 3};\n"
    "        shift_left(l, counts[c]);\n"
    "        shift_right(r, counts[c]);\n"
    "        if (l[0] != 0x8123456789abcdefull << counts[c] || l[1] != 3ull << counts[c] || r[0] != 0x8123456789abcdefull >> counts[c] ||\n"
    "            r[1] != 3ull >> counts[c]) { printf(\"count %llu\\n\", (unsigned long long)counts[c]); return 1; }\n"
    "    }\n"
    "    return 0;\n"
    "}\n";

/* `name`(p, n): *p = *p << n or >> n, two u64 lanes by one u64 count. */
static void add_lane_shift(anvil_ctx_t *ctx, anvil_module_t *module, const char *name, bool left)
{
    anvil_type_t *u64 = anvil_type_u64(ctx), *lanes = anvil_type_vector(ctx, u64, 2);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, lanes), u64};
    anvil_func_t *func = anvil_func_create(module, name, anvil_type_func(ctx, anvil_type_void(ctx), params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    anvil_value_t *value = anvil_build_load(ctx, lanes, anvil_func_get_param(func, 0), "value");
    anvil_value_t *count = anvil_func_get_param(func, 1);
    anvil_value_t *shifted = left ? anvil_build_shl(ctx, value, count, "shifted") : anvil_build_shr(ctx, value, count, "shifted");
    anvil_build_store(ctx, shifted, anvil_func_get_param(func, 0));
    anvil_build_ret_void(ctx);
}

static void test_lane_shift_count(void)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_X86, NULL);
        if (!ctx || anvil_ctx_set_cpu(ctx, ANVIL_CPU_X86_PENTIUM4) != ANVIL_OK) {
            CHECK(false, "i386 Pentium 4 context");
            anvil_ctx_destroy(ctx);
            continue;
        }
        anvil_ctx_set_opt_level(ctx, levels[l]);
        anvil_module_t *module = anvil_module_create(ctx, "lanes");
        add_lane_shift(ctx, module, "shift_left", true);
        add_lane_shift(ctx, module, "shift_right", false);
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        char message[128];
        snprintf(message, sizeof(message), "i386 Pentium 4 O%d: u64 lanes shift by a u64 count", levels[l] ? 2 : 0);
        CHECK(generated && strstr(assembly, "\tpsllq ") && strstr(assembly, "\tpsrlq "), message);
        if (generated)
            CHECK(anvil_test_host.run_i386(assembly, lane_shift_driver, message) <= 0, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

static const char rotate_driver[] =
    "#include <stdint.h>\n"
    "#include <stdio.h>\n"
    "extern uint32_t rotate(uint32_t, uint64_t);\n"
    "int main(void) {\n"
    "    static const uint64_t counts[] = {0, 1, 13, 31, 32, 33, 0x100000005ull, 0xffffffff0000001full};\n"
    "    for (unsigned c = 0; c < sizeof(counts) / sizeof(counts[0]); c++) {\n"
    "        unsigned k = (unsigned)(counts[c] % 32);\n"
    "        uint32_t want = k ? (0x80123457u << k) | (0x80123457u >> (32 - k)) : 0x80123457u;\n"
    "        if (rotate(0x80123457u, counts[c]) != want) { printf(\"count %llu\\n\", (unsigned long long)counts[c]); return 1; }\n"
    "    }\n"
    "    return 0;\n"
    "}\n";

/* rotate(x, n): x rotated left by a u64 count, on every pair target that
 * prices a 32-bit rotate (the count lowered from its low word): all but
 * S/390 (RLL is z/Architecture's) and m68k (its rol.l is not priced yet,
 * doc/REVIEW.md R106), whose rotates are shifts. */
static void test_rotate_count(const target_t *target)
{
    static const anvil_opt_level_t levels[] = {ANVIL_OPT_NONE, ANVIL_OPT_STANDARD};
    for (size_t l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
        anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
        if (!ctx || anvil_ctx_set_cpu(ctx, target->cpu) != ANVIL_OK) {
            CHECK(false, "rotate context");
            anvil_ctx_destroy(ctx);
            continue;
        }
        anvil_ctx_set_opt_level(ctx, levels[l]);
        anvil_type_t *u32 = anvil_type_u32(ctx), *u64 = anvil_type_u64(ctx);
        char message[128];
        snprintf(message, sizeof(message), "%s O%d: a u32 rotated by a u64 count", target->name, levels[l] ? 2 : 0);
        bool priced = anvil_vector_shape_cost(ctx, ANVIL_OP_ROTL, u32, ANVIL_VECTOR_SHAPE_SCALAR) != 0;
        CHECK(priced || target->arch == ANVIL_ARCH_S390 || target->arch == ANVIL_ARCH_M68K, message);
        if (!priced) {
            anvil_ctx_destroy(ctx);
            continue;
        }
        anvil_module_t *module = anvil_module_create(ctx, "rotate");
        anvil_type_t *params[] = {u32, u64};
        anvil_func_t *func = anvil_func_create(module, "rotate", anvil_type_func(ctx, u32, params, 2, false), ANVIL_LINK_EXTERNAL);
        anvil_set_insert_point(ctx, anvil_func_get_entry(func));
        anvil_build_ret(ctx, anvil_build_rotl(ctx, anvil_func_get_param(func, 0), anvil_func_get_param(func, 1), "rotated"));
        char *assembly = NULL;
        size_t length = 0;
        bool generated = anvil_module_codegen(module, &assembly, &length) == ANVIL_OK && assembly;
        CHECK(generated, message);
        if (generated && target->arch == ANVIL_ARCH_X86)
            CHECK(anvil_test_host.run_i386(assembly, rotate_driver, message) <= 0, message);
        free(assembly);
        anvil_module_destroy(module);
        anvil_ctx_destroy(ctx);
    }
}

static bool lowers_verified(anvil_mir_func_t *mir)
{
    char error[160];
    return mir && anvil_mir_verify(mir, error, sizeof(error));
}

static void test_double_image(const target_t *target)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    anvil_ctx_set_cpu(ctx, target->cpu);
    anvil_module_t *module = anvil_module_create(ctx, "images");
    anvil_type_t *f64 = anvil_type_f64(ctx), *u64 = anvil_type_u64(ctx);
    char message[160];

    /* bits(d) = bitcast d to u64 */
    anvil_type_t *one_f64[] = {f64};
    anvil_func_t *bits = new_func(module, "bits", u64, one_f64, 1);
    anvil_build_ret(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(bits, 0), u64, "bits"));
    anvil_mir_func_t *mir = lower(target->arch, bits);
    snprintf(message, sizeof(message), "%s: a double's image reaches a pair through one frame object", target->name);
    CHECK(lowers_verified(mir) && count_op(mir, ANVIL_MIR_OP_FRAME_ADDR, false, 0) == 1 && count_access(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_REG_FPR, 64, 0) == 1 &&
              count_access(mir, ANVIL_MIR_OP_LOAD, ANVIL_MIR_REG_GPR, 32, 0) == 1 && count_access(mir, ANVIL_MIR_OP_LOAD, ANVIL_MIR_REG_GPR, 32, 4) == 1,
          message);
    anvil_mir_func_destroy(mir);

    /* value(x) = bitcast x to f64 */
    anvil_type_t *one_u64[] = {u64};
    anvil_func_t *value = new_func(module, "value", f64, one_u64, 1);
    anvil_build_ret(ctx, anvil_build_bitcast(ctx, anvil_func_get_param(value, 0), f64, "value"));
    mir = lower(target->arch, value);
    /* ColdFire returns the double in d0:d1, through a second image. */
    size_t images = target->cpu == ANVIL_CPU_M68K_5475 ? 2 : 1;
    snprintf(message, sizeof(message), "%s: a pair's image reaches a double through one frame object", target->name);
    CHECK(lowers_verified(mir) && count_op(mir, ANVIL_MIR_OP_FRAME_ADDR, false, 0) == images && count_access(mir, ANVIL_MIR_OP_LOAD, ANVIL_MIR_REG_FPR, 64, 0) == 1 &&
              count_access(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_REG_GPR, 32, 0) == 1 && count_access(mir, ANVIL_MIR_OP_STORE, ANVIL_MIR_REG_GPR, 32, 4) == 1,
          message);
    anvil_mir_func_destroy(mir);

    char *output = NULL;
    size_t length = 0;
    snprintf(message, sizeof(message), "%s: both bitcasts generate code", target->name);
    CHECK(anvil_module_codegen(module, &output, &length) == ANVIL_OK && length > 0, message);
    free(output);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

/* ColdFire returns a float in d0: one BITCAST each way, no frame object. */
static void test_coldfire_float_result(void)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(ANVIL_ARCH_M68K, NULL);
    anvil_ctx_set_cpu(ctx, ANVIL_CPU_M68K_5475);
    anvil_module_t *module = anvil_module_create(ctx, "floats");
    anvil_type_t *f32 = anvil_type_f32(ctx);
    anvil_type_t *one_f32[] = {f32};
    anvil_func_t *callee = anvil_func_declare(module, "half", anvil_type_func(ctx, f32, one_f32, 1, false));
    anvil_func_t *twice = new_func(module, "twice", f32, one_f32, 1);
    anvil_value_t *args[] = {anvil_func_get_param(twice, 0)};
    anvil_value_t *half = NULL;
    CHECK(anvil_build_call_checked(ctx, anvil_func_get_value(callee), args, 1, "half", &half), "m68k 5475: the float call builds");
    anvil_build_ret(ctx, anvil_build_fadd(ctx, half, half, "twice"));
    anvil_mir_func_t *mir = lower(ANVIL_ARCH_M68K, twice);
    CHECK(lowers_verified(mir) && count_op(mir, ANVIL_MIR_OP_BITCAST, false, 0) == 2 && count_op(mir, ANVIL_MIR_OP_FRAME_ADDR, false, 0) == 0,
          "m68k 5475: a float result moves to and from d0 by BITCAST");
    anvil_mir_func_destroy(mir);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
}

int main(void)
{
    for (size_t t = 0; t < sizeof(targets) / sizeof(targets[0]); t++) {
        test_target(&targets[t]);
        test_rotate_count(&targets[t]);
    }
    test_lane_shift_count();
    static const target_t images[] = {
        {ANVIL_ARCH_X86, ANVIL_CPU_X86_PENTIUM4, "pentium4", true},  {ANVIL_ARCH_X86, ANVIL_CPU_X86_I486, "i486", false},
        {ANVIL_ARCH_PPC32, ANVIL_CPU_PPC_G4, "ppc32", true},         {ANVIL_ARCH_S370, ANVIL_CPU_S370_BASE, "s370", true},
        {ANVIL_ARCH_S370_XA, ANVIL_CPU_S370_XA, "s370-xa", true},    {ANVIL_ARCH_S390, ANVIL_CPU_S390_G5, "s390", true},
        {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_68020, "m68k 68020", false}, {ANVIL_ARCH_M68K, ANVIL_CPU_M68K_5475, "m68k 5475", false},
    };
    for (size_t t = 0; t < sizeof(images) / sizeof(images[0]); t++)
        test_double_image(&images[t]);
    test_coldfire_float_result();
    if (failures) {
        fprintf(stderr, "%d pair lowering regression check(s) failed\n", failures);
        return 1;
    }
    printf("pair lowering regression tests passed\n");
    return 0;
}
