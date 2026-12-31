/*
 * ANVIL - ARM64 (AArch64) Backend
 * 
 * Main backend file - lifecycle, code generation entry points.
 * 
 * Little-endian, stack grows downward
 * Generates GAS syntax (GNU Assembler)
 * Uses AAPCS64 (ARM 64-bit Procedure Call Standard)
 * Supports both Linux (ELF) and Darwin/macOS (Mach-O) ABIs
 */

#include "arm64_internal.h"
#include "../common/decimal_mir.h"
#include "anvil/anvil_arm64_mir.h"
#include "../common/gnu_data.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* ============================================================================
 * Architecture Info
 * ============================================================================ */

/* ============================================================================
 * Backend Lifecycle
 * ============================================================================ */

static anvil_error_t arm64_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    arm64_backend_t *priv = calloc(1, sizeof(arm64_backend_t));
    if (!priv) return ANVIL_ERR_NOMEM;
    
    anvil_strbuf_init(&priv->code);
    anvil_strbuf_init(&priv->data);
    priv->ctx = ctx;

    be->priv = priv;
    return ANVIL_OK;
}

static void arm64_cleanup(anvil_backend_t *be)
{
    if (!be || !be->priv) return;
    
    arm64_backend_t *priv = be->priv;
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_destroy(&priv->data);
    free(priv);
    be->priv = NULL;
}

static void arm64_reset(anvil_backend_t *be)
{
    (void)be;
}

/* ============================================================================
 * Function Emission
 * ============================================================================ */

/* `lines`: the module's file table is printed, so the function prints its
 * line rows (doc/BACKENDS.md, "Debug Information"). */
static anvil_error_t arm64_emit_func(arm64_backend_t *be, anvil_func_t *func, bool lines)
{
    if (!be || !func) return ANVIL_ERR_INVALID_ARG;
    if (func->is_declaration) return ANVIL_OK;

    if (!arm64_backend_abi(be)) {
        if (be->ctx) {
            anvil_set_error(be->ctx, ANVIL_ERR_CODEGEN,
                            "ARM64 MachineIR codegen supports SysV and Darwin ABIs");
        }
        return ANVIL_ERR_CODEGEN;
    }

    anvil_ctx_clear_error(be->ctx);
    anvil_mir_func_t *mir = anvil_arm64_lower_func_to_mir(func);
    if (!mir) {
        anvil_set_error_with_cause(be->ctx, ANVIL_ERR_CODEGEN,
                        "ARM64 MachineIR lowering failed for function %s",
                        func->name ? func->name : "<anonymous>");
        return ANVIL_ERR_CODEGEN;
    }
    if (lines)
        anvil_mir_func_set_debug_source(mir, func);

    bool ok = anvil_arm64_regalloc_mir(mir);
    char *mir_text = NULL;
    size_t mir_len = 0;
    if (ok) {
        ok = anvil_arm64_emit_mir_abi(mir, be->ctx->abi, &mir_text, &mir_len);
    }
    anvil_mir_func_destroy(mir);

    if (!ok || !mir_text) {
        free(mir_text);
        anvil_set_error_with_cause(be->ctx, ANVIL_ERR_CODEGEN,
                        "ARM64 MachineIR emission failed for function %s",
                        func->name ? func->name : "<anonymous>");
        return ANVIL_ERR_CODEGEN;
    }

    (void)mir_len;
    anvil_strbuf_append(&be->code, mir_text);
    anvil_strbuf_append(&be->code, "\n");
    free(mir_text);
    return ANVIL_OK;
}

/* ============================================================================
 * Global Variables
 * ============================================================================ */

/* How the module's data is printed. */
static anvil_gnu_globals_config_t arm64_globals_config(const arm64_abi_desc_t *abi)
{
    return (anvil_gnu_globals_config_t){
        .format = abi->format,
        .symbol_prefix = abi->symbol_prefix,
        .pointer_size = 8,
        .reserved_name = arm64_register_name,
    };
}

/* ============================================================================
 * String Constants
 * ============================================================================ */

/* ============================================================================
 * Code Generation Entry Points
 * ============================================================================ */

static anvil_error_t arm64_codegen_module(anvil_backend_t *be, anvil_module_t *mod,
                                          char **output, size_t *len)
{
    if (!be || !mod || !output) return ANVIL_ERR_INVALID_ARG;
    *output = NULL;
    if (len) *len = 0;

    arm64_backend_t *priv = be->priv;

    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_destroy(&priv->data);
    anvil_strbuf_init(&priv->code);
    anvil_strbuf_init(&priv->data);
    
    const arm64_abi_desc_t *abi = arm64_backend_abi(priv);
    if (!abi) {
        anvil_set_error(be->ctx, ANVIL_ERR_CODEGEN, "ARM64 supports the Linux (SysV) and Darwin ABIs");
        return ANVIL_ERR_CODEGEN;
    }
    anvil_strbuf_append(&priv->code, abi->module_header);
    /* The assembler accepts an extension's instructions only once told it
     * is there: each one the printer emits and the CPU has. */
    for (const anvil_cpu_feature_info_t *feature = anvil_cpu_feature_table(ANVIL_ARCH_ARM64); feature->name; feature++) {
        if (feature->printed && feature->assembler_extension && anvil_ctx_has_feature(be->ctx, feature->feature))
            anvil_strbuf_appendf(&priv->code, "\t.arch_extension %s\n", feature->assembler_extension);
    }
    anvil_gnu_globals_config_t globals = arm64_globals_config(abi);
    anvil_dwarf_unit_t unit;
    anvil_dwarf_module_begin(&unit, &priv->code, mod, &globals);

    /* Emit functions (prepare_ir already called by anvil_module_codegen) */
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        anvil_error_t err = arm64_emit_func(priv, func, true);
        if (err != ANVIL_OK) {
            anvil_dwarf_module_abandon(&unit);
            return err;
        }
    }

    anvil_ctx_clear_error(be->ctx);
    if (!anvil_gnu_emit_globals(&priv->data, mod, &globals)) {
        anvil_dwarf_module_abandon(&unit);
        anvil_set_error_with_cause(be->ctx, ANVIL_ERR_CODEGEN,
                        "ARM64 global initializer is not representable");
        return ANVIL_ERR_CODEGEN;
    }
    anvil_dwarf_module_end(&unit, &priv->data);
    if (priv->code.failed || priv->data.failed) return ANVIL_ERR_NOMEM;
    
    /* Combine output */
    return anvil_obj_finish_module(be->ctx, &priv->code, &priv->data, abi->format, output, len);
}

static anvil_error_t arm64_codegen_func(anvil_backend_t *be, anvil_func_t *func,
                                        char **output, size_t *len)
{
    if (!be || !func || !output) return ANVIL_ERR_INVALID_ARG;
    *output = NULL;
    if (len) *len = 0;
    
    arm64_backend_t *priv = be->priv;
    
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_init(&priv->code);
    
    anvil_error_t err = arm64_emit_func(priv, func, false);
    if (err != ANVIL_OK) return err;
    if (priv->code.failed) return ANVIL_ERR_NOMEM;
    
    *output = anvil_strbuf_detach(&priv->code, len);
    return *output ? ANVIL_OK : ANVIL_ERR_NOMEM;
}

/* ============================================================================
 * Backend Registration
 * ============================================================================ */

/* va_arg / va_copy follow the context's ABI. */
static const arm64_abi_desc_t *arm64_va_abi(anvil_backend_t *be)
{
    const arm64_abi_desc_t *abi = be->ctx ? arm64_get_abi_desc(be->ctx->abi) : NULL;
    if (!abi && be->ctx)
        anvil_set_error(be->ctx, ANVIL_ERR_INVALID_TYPE, "ARM64 variadic arguments need the Linux or Darwin ABI");
    return abi;
}

static anvil_value_t *arm64_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    const arm64_abi_desc_t *abi = arm64_va_abi(be);
    return abi ? abi->build_va_arg(be, storage, type, name) : NULL;
}

static anvil_value_t *arm64_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name)
{
    const arm64_abi_desc_t *abi = arm64_va_abi(be);
    return abi ? abi->build_va_copy(be, cursor, name) : NULL;
}

static bool arm64_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor)
{
    const arm64_abi_desc_t *abi = arm64_va_abi(be);
    return abi && abi->build_va_copy_into(be, destination, cursor);
}

static bool arm64_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type)
{
    (void)be;
    return anvil_atomic_type_valid(type);
}

static bool arm64_sibling_calls(anvil_backend_t *be)
{
    const arm64_abi_desc_t *abi = arm64_backend_abi(be->priv);
    return abi && abi->sibling_calls;
}

static size_t arm64_max_stack_alignment(anvil_backend_t *be)
{
    const arm64_abi_desc_t *abi = arm64_backend_abi(be->priv);
    return abi ? abi->stack_alignment : 0;
}

static size_t arm64_max_global_alignment(anvil_backend_t *be)
{
    const arm64_abi_desc_t *abi = arm64_backend_abi(be->priv);
    return abi ? abi->format->max_alignment : 0;
}

static bool arm64_reloc_model_supported(anvil_backend_t *be, anvil_reloc_model_t model)
{
    const arm64_abi_desc_t *abi = arm64_backend_abi(be->priv);
    return abi && (abi->reloc_models & (1u << model));
}

/* anvil_backend_ops_t.shift_subtract_multiplies: mul takes three or more
 * cycles on ARMv8 cores, lsl and sub one each. */
static bool arm64_shift_subtract_multiplies(anvil_backend_t *be)
{
    (void)be;
    return true;
}

/* anvil_backend_ops_t.division_cost: sdiv and udiv take up to 12 cycles on
 * a word and 20 on a doubleword (Cortex-A72, Neoverse N1); a remainder
 * multiplies the quotient back (msub). */
static unsigned arm64_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type)
{
    (void)be;
    return anvil_division_cost_multiplying_back(operation, anvil_type_bit_width(type) > 32 ? 20 : 12);
}

/* anvil_backend_ops_t.compare_immediate: cmp and cmn take an unsigned
 * 12-bit value, plain or shifted left 12 (arm64_arith_immediate); narrower
 * operands compare in a 32-bit register. */
static bool arm64_takes_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned)
{
    (void)be;
    (void)is_unsigned;
    return arm64_compare_immediate(value, bits > 32 ? 64 : 32);
}

/* anvil_backend_ops_t.operation_immediate: narrower operands work in a
 * 32-bit register. */
static bool arm64_takes_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits)
{
    (void)be;
    return arm64_operation_immediate(op, value, bits > 32 ? 64 : 32);
}

static anvil_cpu_model_t arm64_default_cpu(anvil_backend_t *be)
{
    const arm64_abi_desc_t *abi = arm64_backend_abi(be->priv);
    return abi ? abi->default_cpu : ANVIL_CPU_GENERIC;
}

static anvil_reloc_model_t arm64_default_reloc_model(anvil_backend_t *be)
{
    const arm64_abi_desc_t *abi = arm64_backend_abi(be->priv);
    return abi ? abi->default_reloc : ANVIL_RELOC_STATIC;
}

static size_t arm64_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS])
{
    (void)cc;
    const arm64_abi_desc_t *abi = be->ctx ? arm64_get_abi_desc(be->ctx->abi) : NULL;
    arm64_agg_plan_t plan;
    if (!abi || !abi->classify_aggregate(type, is_return, &plan) || plan.placement != ARM64_AGG_REGS)
        return 0;
    return anvil_agg_register_parts(plan.parts, plan.num_parts, arm64_agg_target, parts);
}

/* anvil_backend_ops_t.select_branchless: csel and fcsel take every
 * integer and FP select, whatever its condition. */
static bool arm64_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query)
{
    (void)be;
    return query->kind != ANVIL_SELECT_OTHER;
}

const anvil_backend_ops_t anvil_backend_arm64 = {
    .name = "ARM64",
    .arch = ANVIL_ARCH_ARM64,
    .init = arm64_init,
    .cleanup = arm64_cleanup,
    .reset = arm64_reset,
    .codegen_module = arm64_codegen_module,
    .codegen_func = arm64_codegen_func,
    .get_arch_info = anvil_backend_arch_info,
    .atomic_is_lock_free = arm64_atomic_is_lock_free,
    .build_va_arg = arm64_build_va_arg,
    .build_va_copy = arm64_build_va_copy,
    .build_va_copy_into = arm64_build_va_copy_into,
    .param_attr_support = (1u << ANVIL_PARAM_BYVAL) | (1u << ANVIL_PARAM_SRET),
    .abi_support = (1u << ANVIL_ABI_SYSV) | (1u << ANVIL_ABI_DARWIN),
    .reloc_model_supported = arm64_reloc_model_supported,
    .vector_operation_cost = arm64_vector_operation_cost,
    .preferred_vector_bytes = arm64_preferred_vector_bytes,
    .shift_subtract_multiplies = arm64_shift_subtract_multiplies,
    .division_cost = arm64_division_cost,
    .decimal_lowering = anvil_decimal_integer_lowering,
    .select_branchless = arm64_select_branchless,
    .compare_immediate = arm64_takes_compare_immediate,
    .operation_immediate = arm64_takes_operation_immediate,
    .default_reloc_model = arm64_default_reloc_model,
    .sibling_calls = arm64_sibling_calls,
    .max_stack_alignment = arm64_max_stack_alignment,
    .max_global_alignment = arm64_max_global_alignment,
    .default_cpu = arm64_default_cpu,
    .aggregate_register_parts = arm64_aggregate_register_parts,
};
