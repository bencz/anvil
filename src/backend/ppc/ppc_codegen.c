#include "ppc_internal.h"

#include "../common/gnu_data.h"

static bool ppc_validate_config(anvil_backend_t *be, const anvil_ppc_target_desc_t *desc)
{
    if (!be->ctx)
        return true;

    const ppc_abi_ops_t *abi = desc->abi_ops;

    if (be->ctx->arch != desc->arch || (be->ctx->abi != ANVIL_ABI_DEFAULT && be->ctx->abi != abi->abi) || (be->ctx->syntax != ANVIL_SYNTAX_DEFAULT && be->ctx->syntax != abi->syntax)) {
        anvil_set_error(be->ctx, ANVIL_ERR_CODEGEN, "%s requires its %s ABI policy and GAS syntax", desc->name, abi->name);
        return false;
    }

    return true;
}

/* How the module's data is printed. */
static anvil_gnu_globals_config_t ppc_globals_config(const anvil_ppc_target_desc_t *desc)
{
    return (anvil_gnu_globals_config_t){
        .format = &anvil_obj_format_elf,
        .symbol_prefix = "",
        .pointer_size = (size_t)desc->word_size,
    };
}

/* The ISA levels from ISA 2.06 (POWER7) on, newest first, by the features
 * that first appear in each, as GNU as's .machine names them: it then
 * takes the instructions the CPU's features let the printer emit, and
 * rejects later ones (by default it takes no VSX on big-endian or 32-bit
 * targets, nothing past POWER8 on little-endian ones; LLVM's assembler
 * takes every instruction and accepts the directive). */
static const struct {
    anvil_cpu_features_t features;
    const char *machine;
} ppc_machines[] = {
    {ANVIL_FEATURE_PPC_ISA310 | ANVIL_FEATURE_PPC_PREFIXED | ANVIL_FEATURE_PPC_PCREL | ANVIL_FEATURE_PPC_POWER10_VEC | ANVIL_FEATURE_PPC_MMA, "power10"},
    {ANVIL_FEATURE_PPC_ISA300 | ANVIL_FEATURE_PPC_POWER9_VEC, "power9"},
    {ANVIL_FEATURE_PPC_DIRECT_MOVE | ANVIL_FEATURE_PPC_POWER8_VEC | ANVIL_FEATURE_PPC_PARTWORD_ATOMICS | ANVIL_FEATURE_PPC_HTM, "power8"},
    {ANVIL_FEATURE_PPC_VSX | ANVIL_FEATURE_PPC_FPCVT | ANVIL_FEATURE_PPC_POPCNTD | ANVIL_FEATURE_PPC_LDBRX, "power7"},
};

static const char *ppc_machine_name(anvil_cpu_features_t features)
{
    for (size_t i = 0; i < sizeof(ppc_machines) / sizeof(ppc_machines[0]); i++)
        if (features & ppc_machines[i].features)
            return ppc_machines[i].machine;
    return NULL;
}

static const char *ppc_variant_display_name(anvil_ppc_variant_t variant)
{
    switch (variant) {
    case ANVIL_PPC_VARIANT_PPC32:
        return "PowerPC 32-bit";
    case ANVIL_PPC_VARIANT_PPC64:
        return "PowerPC 64-bit big-endian ELFv1";
    case ANVIL_PPC_VARIANT_PPC64LE:
        return "PowerPC 64-bit little-endian ELFv2";
    default:
        return "PowerPC";
    }
}

/* `lines`: the module's file table is printed, so the function prints its
 * line rows (doc/BACKENDS.md, "Debug Information"). */
static anvil_error_t ppc_codegen_function(anvil_backend_t *be, anvil_func_t *func, anvil_ppc_variant_t variant, bool lines, char **output, size_t *len)
{
    if (!be || !func || !output)
        return ANVIL_ERR_INVALID_ARG;
    *output = NULL;
    if (len)
        *len = 0;

    const anvil_ppc_target_desc_t *desc = anvil_ppc_get_target_desc(variant);

    if (!desc)
        return ANVIL_ERR_INVALID_ARG;

    if (!ppc_validate_config(be, desc))
        return ANVIL_ERR_CODEGEN;

    if (func->is_declaration) {
        *output = calloc(1, 1);
        return *output ? ANVIL_OK : ANVIL_ERR_NOMEM;
    }

    anvil_ctx_clear_error(be->ctx);
    anvil_mir_func_t *mir = anvil_ppc_lower_func_to_mir(func, variant);
    if (!mir) {
        anvil_set_error_with_cause(be->ctx, ANVIL_ERR_CODEGEN, "PowerPC MachineIR lowering failed for function %s", func->name ? func->name : "<anonymous>");
        return ANVIL_ERR_CODEGEN;
    }
    if (lines)
        anvil_mir_func_set_debug_source(mir, func);

    bool ok = anvil_ppc_regalloc_mir_features(mir, variant, be->ctx->cpu_features);
    char *mir_text = NULL;
    size_t mir_len = 0;
    if (ok)
        ok = ppc_emit_mir_reloc(mir, variant, be->ctx->cpu_features, anvil_ctx_get_reloc_model(be->ctx), &mir_text, &mir_len);
    anvil_mir_func_destroy(mir);

    if (!ok || !mir_text) {
        free(mir_text);
        anvil_set_error_with_cause(be->ctx, ANVIL_ERR_CODEGEN, "PowerPC MachineIR emission failed for function %s", func->name ? func->name : "<anonymous>");
        return ANVIL_ERR_CODEGEN;
    }

    *output = mir_text;
    if (len)
        *len = mir_len;
    return ANVIL_OK;
}

anvil_error_t anvil_ppc_codegen_func(anvil_backend_t *be, anvil_func_t *func, anvil_ppc_variant_t variant, char **output, size_t *len)
{
    return ppc_codegen_function(be, func, variant, false, output, len);
}

anvil_error_t anvil_ppc_codegen_module(anvil_backend_t *be, anvil_module_t *mod, anvil_ppc_variant_t variant, char **output, size_t *len)
{
    if (!be || !mod || !output)
        return ANVIL_ERR_INVALID_ARG;
    *output = NULL;
    if (len)
        *len = 0;

    const anvil_ppc_target_desc_t *desc = anvil_ppc_get_target_desc(variant);
    if (!desc)
        return ANVIL_ERR_INVALID_ARG;

    if (!ppc_validate_config(be, desc))
        return ANVIL_ERR_CODEGEN;

    anvil_strbuf_t result;
    anvil_strbuf_init(&result);
    anvil_strbuf_appendf(&result, "# Generated by ANVIL for %s\n", ppc_variant_display_name(variant));
    const char *machine = ppc_machine_name(be->ctx ? be->ctx->cpu_features : 0);
    if (machine)
        anvil_strbuf_appendf(&result, "\t.machine %s\n", machine);

    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        if (func->is_declaration) {
            anvil_strbuf_appendf(&result, "\t.extern %s\n", func->name);
        }
    }
    anvil_gnu_globals_config_t globals = ppc_globals_config(desc);
    anvil_dwarf_unit_t unit;
    anvil_dwarf_module_begin(&unit, &result, mod, &globals);

    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        if (func->is_declaration)
            continue;

        char *func_text = NULL;
        size_t func_len = 0;
        anvil_error_t err = ppc_codegen_function(be, func, variant, true, &func_text, &func_len);
        if (err != ANVIL_OK) {
            anvil_dwarf_module_abandon(&unit);
            anvil_strbuf_destroy(&result);
            free(func_text);
            return err;
        }
        if (func_text) {
            (void)func_len;
            anvil_strbuf_append(&result, func_text);
            anvil_strbuf_append(&result, "\n");
            free(func_text);
        }
    }

    anvil_ctx_clear_error(be->ctx);
    if (!anvil_gnu_emit_globals(&result, mod, &globals)) {
        anvil_dwarf_module_abandon(&unit);
        anvil_strbuf_destroy(&result);
        anvil_set_error_with_cause(be->ctx, ANVIL_ERR_CODEGEN, "PowerPC global initializer is not representable");
        return ANVIL_ERR_CODEGEN;
    }
    anvil_dwarf_module_end(&unit, &result);
    anvil_obj_emit_module_end(&result, &anvil_obj_format_elf);

    if (result.failed) {
        anvil_strbuf_destroy(&result);
        return ANVIL_ERR_NOMEM;
    }
    *output = anvil_strbuf_detach(&result, len);
    return *output ? ANVIL_OK : ANVIL_ERR_NOMEM;
}

const anvil_ppc_target_desc_t *ppc_backend_desc(const anvil_backend_t *be)
{
    for (anvil_ppc_variant_t variant = ANVIL_PPC_VARIANT_PPC32; variant <= ANVIL_PPC_VARIANT_PPC64LE; variant++) {
        const anvil_ppc_target_desc_t *desc = anvil_ppc_get_target_desc(variant);
        if (desc && be && be->ops && desc->arch == be->ops->arch)
            return desc;
    }
    return NULL;
}

anvil_error_t anvil_ppc_backend_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    (void)ctx;
    return ppc_backend_desc(be) ? ANVIL_OK : ANVIL_ERR_NO_BACKEND;
}

void anvil_ppc_backend_cleanup(anvil_backend_t *be)
{
    (void)be;
}

void anvil_ppc_backend_reset(anvil_backend_t *be)
{
    (void)be;
}

anvil_error_t anvil_ppc_backend_codegen_module(anvil_backend_t *be, anvil_module_t *mod, char **output, size_t *len)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc ? anvil_ppc_codegen_module(be, mod, desc->variant, output, len) : ANVIL_ERR_NO_BACKEND;
}

anvil_error_t anvil_ppc_backend_codegen_func(anvil_backend_t *be, anvil_func_t *func, char **output, size_t *len)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc ? anvil_ppc_codegen_func(be, func, desc->variant, output, len) : ANVIL_ERR_NO_BACKEND;
}

/* Reservation loops cover every size up to the register width. */
bool anvil_ppc_backend_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc && anvil_atomic_type_valid(type) && type->size <= desc->word_size;
}

/* The cores that multiply in four or more cycles and shift or subtract in
 * one or two (POWER8 and later, IBM's POWER8/9 user manuals); earlier cores
 * keep mulli.  A tuning fact of the core, not of its instruction set. */
static const anvil_cpu_model_t ppc_slow_multiply_cores[] = {
    ANVIL_CPU_PPC64_POWER8,
    ANVIL_CPU_PPC64_POWER9,
    ANVIL_CPU_PPC64_POWER10,
    ANVIL_CPU_PPC64_POWER11,
};

bool anvil_ppc_backend_shift_subtract_multiplies(anvil_backend_t *be)
{
    if (!be)
        return false;
    anvil_cpu_model_t model = anvil_ctx_get_cpu(be->ctx);
    for (size_t i = 0; i < sizeof ppc_slow_multiply_cores / sizeof ppc_slow_multiply_cores[0]; i++) {
        if (ppc_slow_multiply_cores[i] == model)
            return true;
    }
    return false;
}

/* divw and divwu take some 20 cycles, divd and divdu 36 (the 7450, POWER7
 * to POWER9); a remainder multiplies the quotient back and subtracts. */
unsigned anvil_ppc_backend_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type)
{
    (void)be;
    return anvil_division_cost_multiplying_back(operation, anvil_type_bit_width(type) > 32 ? 36 : 20);
}

/* anvil_backend_ops_t.select_branchless: isel for integers
 * (ppc_isel_selects); an FP value only on POWER9, by the FP compare right
 * before, where one VSX compare gives its mask (ppc_vsx_fp_selects,
 * ppc_vsx_fp_mask_compare, as ppc_fp_select_plan; fsel, for a compare
 * with zero alone, is not told apart).  Every other select branches around
 * a copy. */
bool anvil_ppc_backend_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query)
{
    anvil_cpu_features_t features = anvil_ctx_get_cpu_features(be->ctx);
    anvil_mir_cond_t cond;
    bool inverted;
    if (query->kind == ANVIL_SELECT_INTEGER)
        return ppc_isel_selects(features);
    return query->kind == ANVIL_SELECT_FLOATING && ppc_vsx_fp_selects(features) && query->fp_compare &&
           anvil_mir_cond_of(ANVIL_MIR_OP_FCMP, query->predicate, &cond) &&
           ppc_vsx_fp_mask_compare(query->fp_environment_kept, cond, &inverted);
}

/* An operand wider than the registers compares in two word compares. */
bool anvil_ppc_backend_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc && bits <= desc->word_size * 8 && ppc_compare_immediate(value, bits > 32, is_unsigned);
}

/* Results in r3/r4 or FPRs, homogeneous floating arguments in FPRs and
 * the other arguments' parameter images in GPRs, each part one access. */
size_t anvil_ppc_backend_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS])
{
    (void)cc;
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    ppc_agg_plan_t plan;
    if (!desc || !desc->abi_ops->classify_aggregate(type, is_return, &plan))
        return 0;
    anvil_agg_part_t image[ANVIL_ABI_MAX_PARTS];
    size_t words = ppc_image_words(desc, plan.size);
    if (plan.placement == PPC_AGG_REGS)
        return anvil_agg_register_parts(plan.parts, plan.num_parts, ppc_agg_target_of(desc), parts);
    if (plan.placement != PPC_AGG_IMAGE || words > ANVIL_ABI_MAX_PARTS)
        return 0;
    for (size_t index = 0; index < words; index++)
        image[index] = ppc_image_part(desc, plan.size, index);
    return anvil_agg_register_parts(image, words, ppc_agg_target_of(desc), parts);
}

bool anvil_ppc_backend_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    bool prefixed = desc && (ppc_usable_features(desc, anvil_ctx_get_cpu_features(be->ctx)) & ANVIL_FEATURE_PPC_PREFIXED);
    return desc && bits <= desc->word_size * 8 && ppc_operation_immediate(op, value, bits > 32, prefixed);
}

anvil_value_t *anvil_ppc_backend_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc ? desc->abi_ops->build_va_arg(be, desc, storage, type, name) : NULL;
}

anvil_value_t *anvil_ppc_backend_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc ? desc->abi_ops->build_va_copy(be, cursor, name) : NULL;
}

bool anvil_ppc_backend_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc && desc->abi_ops->build_va_copy_into(be, destination, cursor);
}

bool anvil_ppc_backend_sibling_calls(anvil_backend_t *be)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc && desc->abi_ops->sibling_calls;
}

size_t anvil_ppc_backend_max_stack_alignment(anvil_backend_t *be)
{
    const anvil_ppc_target_desc_t *desc = ppc_backend_desc(be);
    return desc ? desc->stack_alignment : 0;
}

size_t anvil_ppc_backend_max_global_alignment(anvil_backend_t *be)
{
    (void)be;
    return anvil_obj_format_elf.max_alignment;
}

/* Every PowerPC ELF variant can produce static, PIE and shared-object code. */
bool anvil_ppc_backend_reloc_model_supported(anvil_backend_t *be, anvil_reloc_model_t model)
{
    (void)be;
    return model == ANVIL_RELOC_STATIC || model == ANVIL_RELOC_PIE || model == ANVIL_RELOC_PIC;
}
