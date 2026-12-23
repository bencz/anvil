/* Cross-backend regression for the formal typed GEP walk. */
#include <anvil/anvil.h>
#include <anvil/anvil_internal.h>
#include <anvil/anvil_machine.h>
#include <anvil/anvil_arm64_mir.h>
#include <anvil/anvil_x86_mir.h>
#include <anvil/anvil_x86_64_mir.h>
#include <anvil/anvil_ppc_mir.h>
#include <anvil/anvil_mainframe_mir.h>
#include <anvil/anvil_m68k_mir.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c, m) do { if (!(c)) { fprintf(stderr, "[FAIL] %s\n", (m)); failures++; } } while (0)

static anvil_func_t *build_nested_gep(anvil_ctx_t *ctx,
                                      anvil_module_t **out_mod)
{
    anvil_module_t *mod = anvil_module_create(ctx, "typed_gep_backend");
    if (!mod) return NULL;
    anvil_type_t *i32 = anvil_type_i32(ctx);
    anvil_type_t *array = anvil_type_array(ctx, i32, 4);
    anvil_type_t *fields[] = { i32, anvil_type_i8(ctx), array };
    anvil_type_t *record = anvil_type_literal_struct(ctx, fields, 3, false);
    anvil_type_t *params[] = { i32, i32, anvil_type_i8(ctx),
                               anvil_type_u16(ctx), anvil_type_i64(ctx) };
    anvil_type_t *fn_type = anvil_type_func(ctx, i32, params, 5, false);
    anvil_func_t *fn = anvil_func_create(mod, "nested_gep", fn_type,
                                         ANVIL_LINK_EXTERNAL);
    if (!fn) { anvil_module_destroy(mod); return NULL; }
    anvil_set_insert_point(ctx, anvil_func_get_entry(fn));
    anvil_value_t *base = anvil_build_alloca(ctx, record, "records");
    anvil_value_t *indices[] = {
        anvil_func_get_param(fn, 0), anvil_const_i32(ctx, 2),
        anvil_func_get_param(fn, 1)
    };
    anvil_value_t *element =
        anvil_build_gep(ctx, record, base, indices, 3, "element");
    anvil_build_store(ctx, anvil_const_i32(ctx, 99), element);
    anvil_value_t *signed_indices[] = {
        anvil_func_get_param(fn, 2), anvil_const_i32(ctx, 2),
        anvil_func_get_param(fn, 1)
    };
    anvil_value_t *unsigned_indices[] = {
        anvil_func_get_param(fn, 3), anvil_const_i32(ctx, 2),
        anvil_func_get_param(fn, 1)
    };
    anvil_build_store(ctx, anvil_const_i32(ctx, 11),
        anvil_build_gep(ctx, record, base, signed_indices, 3, "signed.index"));
    anvil_build_store(ctx, anvil_const_i32(ctx, 12),
        anvil_build_gep(ctx, record, base, unsigned_indices, 3, "unsigned.index"));
    anvil_value_t *wide_indices[] = {
        anvil_func_get_param(fn, 4), anvil_const_i32(ctx, 2),
        anvil_func_get_param(fn, 1)
    };
    anvil_build_store(ctx, anvil_const_i32(ctx, 14),
        anvil_build_gep(ctx, record, base, wide_indices, 3, "wide.index"));
    /* Exact constant offset: 1*sizeof(record=24) + field offset 8 +
     * 3*sizeof(i32) = 44 (22 + 6 + 12 = 40 where an i32 is 2-aligned, as on
     * the m68k). This must remain one checked folded displacement. */
    anvil_value_t *constant_indices[] = {
        anvil_const_i32(ctx, 1), anvil_const_i32(ctx, 2),
        anvil_const_i32(ctx, 3)
    };
    anvil_value_t *constant_element = anvil_build_gep(
        ctx, record, base, constant_indices, 3, "constant.element");
    anvil_build_store(ctx, anvil_const_i32(ctx, 77), constant_element);
    anvil_value_t *negative_indices[] = {
        anvil_const_i64(ctx, -1), anvil_const_i32(ctx, 2),
        anvil_const_i32(ctx, 0)
    };
    anvil_build_store(ctx, anvil_const_i32(ctx, 13),
        anvil_build_gep(ctx, record, base, negative_indices, 3,
                        "negative.constant"));
    anvil_build_ret(ctx, anvil_build_load(ctx, i32, element, "loaded"));
    *out_mod = mod;
    return fn;
}

static void check_mir_walk(anvil_mir_func_t *mir, const char *backend,
                           uint16_t pointer_bits, anvil_ctx_t *ctx)
{
    anvil_type_t *fields[] = { anvil_type_i32(ctx), anvil_type_i8(ctx), anvil_type_array(ctx, anvil_type_i32(ctx), 4) };
    anvil_type_t *record = anvil_type_literal_struct(ctx, fields, 3, false);
    int64_t record_size = (int64_t)anvil_type_size(record);
    int64_t array_offset = (int64_t)anvil_type_struct_field_offset(record, 2);
    char message[160];
    snprintf(message, sizeof(message), "%s nested typed GEP should lower", backend);
    CHECK(mir != NULL, message);
    if (!mir) return;
    bool scale_source = false, scale_element = false;
    bool field_offset = false, exact_constant_offset = false;
    bool signed_normalized = false, unsigned_normalized = false;
    bool negative_constant = false;
    bool mul_widths_normalized = true;
    size_t muls = 0;
    for (size_t i = 0; i < anvil_mir_num_instrs(mir); i++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, i, &info)) continue;
        if (info.op == ANVIL_MIR_OP_MOV && info.has_imm && info.imm == record_size)
            scale_source = true;
        if (info.op == ANVIL_MIR_OP_MOV && info.has_imm && info.imm == 4)
            scale_element = true;
        if (info.op == ANVIL_MIR_OP_MOV && info.has_imm && info.imm == array_offset)
            field_offset = true;
        if (info.has_imm && info.imm == record_size + array_offset + 12)
            exact_constant_offset = true;
        if (info.op == ANVIL_MIR_OP_SEXT) signed_normalized = true;
        if (info.op == ANVIL_MIR_OP_ZEXT) unsigned_normalized = true;
        if (info.has_imm && info.imm == array_offset - record_size) negative_constant = true;
        if (info.op == ANVIL_MIR_OP_MUL) {
            muls++;
            const anvil_mir_vreg_info_t *def =
                anvil_mir_get_vreg_info(mir, info.def);
            if (!def || def->size_bits != pointer_bits)
                mul_widths_normalized = false;
            for (size_t u = 0; u < info.num_uses; u++) {
                anvil_mir_vreg_t use = anvil_mir_get_instr_use(mir, i, u);
                const anvil_mir_vreg_info_t *use_info =
                    anvil_mir_get_vreg_info(mir, use);
                if (!use_info || use_info->size_bits != pointer_bits)
                    mul_widths_normalized = false;
            }
        }
    }
    snprintf(message, sizeof(message),
             "%s GEP must scale the first index by sizeof(source)=%lld", backend, (long long)record_size);
    CHECK(scale_source, message);
    snprintf(message, sizeof(message),
             "%s GEP must scale nested array index by sizeof(i32)=4", backend);
    CHECK(scale_element, message);
    snprintf(message, sizeof(message),
             "%s GEP must apply the distinct struct field offset %lld", backend, (long long)array_offset);
    CHECK(field_offset, message);
    snprintf(message, sizeof(message),
             "%s GEP must fold the all-constant nested offset to exactly %lld", backend, (long long)(record_size + array_offset + 12));
    CHECK(exact_constant_offset, message);
    snprintf(message, sizeof(message),
             "%s GEP must sign-extend a dynamic i8 index to pointer width", backend);
    CHECK(signed_normalized, message);
    snprintf(message, sizeof(message),
             "%s GEP must zero-extend a dynamic u16 index to pointer width", backend);
    CHECK(unsigned_normalized, message);
    snprintf(message, sizeof(message),
             "%s GEP must preserve checked negative i64 constant offset %lld", backend, (long long)(array_offset - record_size));
    CHECK(negative_constant, message);
    snprintf(message, sizeof(message),
             "%s GEP dynamic indices/scales must have pointer-width MIR types",
             backend);
    CHECK(mul_widths_normalized, message);
    snprintf(message, sizeof(message),
             "%s GEP must materialize both dynamic scale steps", backend);
    CHECK(muls >= 2, message);
    anvil_mir_func_destroy(mir);
}

static void run_arch(anvil_arch_t arch, const char *name)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(arch, NULL);
    CHECK(ctx != NULL, "typed GEP backend context should be created");
    if (!ctx) return;
    anvil_module_t *mod = NULL;
    anvil_func_t *fn = build_nested_gep(ctx, &mod);
    CHECK(fn != NULL, "typed GEP backend fixture should build");
    if (fn) {
        anvil_mir_func_t *mir = NULL;
        switch (arch) {
            case ANVIL_ARCH_ARM64:
                mir = anvil_arm64_lower_func_to_mir(fn); break;
            case ANVIL_ARCH_X86:
                mir = anvil_x86_lower_func_to_mir(fn); break;
            case ANVIL_ARCH_X86_64:
                mir = anvil_x86_64_lower_func_to_mir(fn); break;
            case ANVIL_ARCH_PPC32:
                mir = anvil_ppc_lower_func_to_mir(fn, ANVIL_PPC_VARIANT_PPC32); break;
            case ANVIL_ARCH_S370:
                mir = anvil_mainframe_lower_func_to_mir(
                    fn, ANVIL_MAINFRAME_VARIANT_S370); break;
            case ANVIL_ARCH_M68K:
                mir = anvil_m68k_lower_func_to_mir(fn); break;
            default: break;
        }
        if (!mir && anvil_ctx_get_error(ctx)[0])
            fprintf(stderr, "[%s diagnostic] %s\n", name,
                    anvil_ctx_get_error(ctx));
        const anvil_arch_info_t *info = anvil_ctx_get_arch_info(ctx);
        check_mir_walk(mir, name, (uint16_t)(info->ptr_size * 8), ctx);
    }
    anvil_module_destroy(mod);
    anvil_ctx_destroy(ctx);
}

/* u16 f(u16 *p, idx x) { return p[x << count]; } with idx as wide as a
 * pointer (narrow: half as wide, extended), the shift also returned added
 * where `shared`, computed in the block before the GEP's where `apart`.
 * The element's scale of 2 and the shift are one shift by count + 1 where
 * the GEP in the shift's block is its only reader, the index pointer-wide
 * and the scale still a pointer-wide value. */
typedef struct {
    anvil_arch_t arch;
    unsigned count;
    bool narrow;
    bool shared;
    bool apart;
    const char *expect;
    const char *reject;
} shifted_index_case_t;

static const shifted_index_case_t shifted_index_cases[] = {
    {ANVIL_ARCH_X86, 4, false, false, false, "shll $5", "shll $4"},
    {ANVIL_ARCH_X86, 4, false, true, false, "shll $4", "shll $5"},
    {ANVIL_ARCH_X86, 4, false, false, true, "shll $4", "shll $5"},
    {ANVIL_ARCH_X86, 29, false, false, false, "shll $30", "shll $29"},
    {ANVIL_ARCH_X86, 30, false, false, false, "shll $30", "$31"},
    {ANVIL_ARCH_X86_64, 4, false, false, false, "shlq $5", "shlq $4"},
    {ANVIL_ARCH_X86_64, 4, true, false, false, "shll $4", "$5"},
    {ANVIL_ARCH_ARM64, 4, false, false, false, "x1, #5", "#4"},
    {ANVIL_ARCH_PPC32, 4, false, false, false, "slwi %r11, %r4, 5", "%r4, 4"},
    {ANVIL_ARCH_PPC64, 4, false, false, false, "sldi %r11, %r4, 5", "%r4, 4"},
    {ANVIL_ARCH_PPC64LE, 4, false, false, false, "sldi %r11, %r4, 5", "%r4, 4"},
    {ANVIL_ARCH_ZARCH, 4, false, false, false, "SLLG  R3,R3,5", "R3,4"},
    {ANVIL_ARCH_S390, 4, false, false, false, "SLL   R3,5", "R3,4"},
    {ANVIL_ARCH_S370, 4, false, false, false, "SLL   R3,5", "R3,4"},
    {ANVIL_ARCH_S370_XA, 4, false, false, false, "SLL   R3,5", "R3,4"},
};

/* `allowance` allocations succeed before one fails (SIZE_MAX: none fails). */
static bool shifted_index_case_with(const shifted_index_case_t *target, size_t allowance)
{
    anvil_ctx_t *ctx = anvil_ctx_create_for_target(target->arch, NULL);
    anvil_module_t *module = anvil_module_create(ctx, "shifted");
    unsigned bits = (unsigned)anvil_ctx_get_arch_info(ctx)->ptr_size * 8 / (target->narrow ? 2 : 1);
    anvil_type_t *index_type = bits == 64 ? anvil_type_i64(ctx) : bits == 32 ? anvil_type_i32(ctx) : anvil_type_i16(ctx);
    anvil_type_t *element = anvil_type_u16(ctx);
    anvil_type_t *params[] = {anvil_type_ptr(ctx, element), index_type};
    anvil_type_t *result = target->shared ? index_type : element;
    anvil_func_t *func = anvil_func_create(module, "f", anvil_type_func(ctx, result, params, 2, false), ANVIL_LINK_EXTERNAL);
    anvil_set_insert_point(ctx, anvil_func_get_entry(func));
    int count = (int)target->count;
    anvil_value_t *amount = bits == 64 ? anvil_const_i64(ctx, count) : bits == 32 ? anvil_const_i32(ctx, count) : anvil_const_i16(ctx, (int16_t)count);
    anvil_value_t *index = anvil_build_shl(ctx, anvil_func_get_param(func, 1), amount, "index");
    if (target->apart) {
        anvil_block_t *next = anvil_block_create(func, "next");
        anvil_build_br(ctx, next);
        anvil_set_insert_point(ctx, next);
    }
    anvil_value_t *loaded = anvil_build_load(ctx, element, anvil_build_gep(ctx, element, anvil_func_get_param(func, 0), &index, 1, "element"), "loaded");
    anvil_build_ret(ctx, target->shared ? anvil_build_add(ctx, anvil_build_zext(ctx, loaded, index_type, "wide"), index, "sum") : loaded);
    char *assembly = NULL;
    size_t length = 0;
    if (allowance != SIZE_MAX)
        anvil_test_fail_alloc_after(ctx, allowance);
    anvil_error_t status = anvil_module_codegen(module, &assembly, &length);
    anvil_test_disable_alloc_fail(ctx);
    bool generated = status == ANVIL_OK && assembly;
    bool valid = allowance != SIZE_MAX ? (generated ? strstr(assembly, target->expect) && !strstr(assembly, target->reject) : status != ANVIL_OK)
                                       : generated && strstr(assembly, target->expect) && !strstr(assembly, target->reject);
    if (!valid)
        fprintf(stderr, "shifted index: arch=%d count=%u narrow=%d shared=%d apart=%d expect=%s reject=%s\n%s\n", (int)target->arch, target->count,
                target->narrow, target->shared, target->apart, target->expect, target->reject, assembly ? assembly : "");
    CHECK(valid, "a shifted GEP index scales by the shift");
    free(assembly);
    anvil_module_destroy(module);
    anvil_ctx_destroy(ctx);
    return generated;
}

static void shifted_index_case(const shifted_index_case_t *target)
{
    shifted_index_case_with(target, SIZE_MAX);
}

/* Every allocation of code generation failing in turn: an error, or the
 * same code once enough succeed. */
static void shifted_index_allocation_failures(void)
{
    bool completed = false;
    for (size_t allowance = 0; allowance < 2000 && !completed; allowance++)
        completed = shifted_index_case_with(&shifted_index_cases[0], allowance);
    CHECK(completed, "shifted index allocation failures run to completion");
}

int main(void)
{
    for (size_t i = 0; i < sizeof(shifted_index_cases) / sizeof(shifted_index_cases[0]); i++)
        shifted_index_case(&shifted_index_cases[i]);
    shifted_index_allocation_failures();
    run_arch(ANVIL_ARCH_ARM64, "ARM64");
    run_arch(ANVIL_ARCH_X86, "x86");
    run_arch(ANVIL_ARCH_X86_64, "x86-64");
    run_arch(ANVIL_ARCH_PPC32, "PPC32");
    run_arch(ANVIL_ARCH_S370, "mainframe");
    run_arch(ANVIL_ARCH_M68K, "m68k");
    if (failures) {
        fprintf(stderr, "typed GEP backend regressions failed: %d\n", failures);
        return 1;
    }
    puts("typed GEP backend regressions passed");
    return 0;
}
