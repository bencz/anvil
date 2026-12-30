#include "../x86_address.h"
#include "../../common/decimal_mir.h"
#include "../x86_32_internal.h"
#include "../x86_tuning.h"
#include "../asm/x86_sse_vector.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static anvil_error_t x86_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    x86_backend_priv_t *priv = calloc(1, sizeof(x86_backend_priv_t));
    if (!priv)
        return ANVIL_ERR_NOMEM;

    anvil_strbuf_init(&priv->code);
    anvil_strbuf_init(&priv->data);
    priv->ctx = ctx;
    priv->syntax = ctx->syntax == ANVIL_SYNTAX_DEFAULT ? ANVIL_SYNTAX_GAS : ctx->syntax;

    be->priv = priv;
    return ANVIL_OK;
}

static void x86_cleanup(anvil_backend_t *be)
{
    if (!be || !be->priv)
        return;

    x86_backend_priv_t *priv = be->priv;
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_destroy(&priv->data);
    free(priv);
    be->priv = NULL;
}

static void x86_reset(anvil_backend_t *be)
{
    (void)be;
}

/* Words and smaller, with CMPXCHG/XADD (i486 and later). 64-bit atomics
 * would need CMPXCHG8B sequences, which the lowering does not produce. */
static bool x86_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type)
{
    return anvil_atomic_type_valid(type) && type->size <= 4 && anvil_ctx_has_feature(be->ctx, ANVIL_FEATURE_X86_I486);
}

/* Position independence where the object format has GOT relocations
 * (the GOT pointer comes from call/pop). */
static bool x86_reloc_model_supported(anvil_backend_t *be, anvil_reloc_model_t model)
{
    const anvil_x86_plat_desc_t *plat = anvil_x86_get_plat_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return plat && plat->format->got_relocations && (model == ANVIL_RELOC_PIE || model == ANVIL_RELOC_PIC);
}

static bool x86_sibling_calls(anvil_backend_t *be)
{
    const anvil_x86_plat_desc_t *plat = anvil_x86_get_plat_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return plat && plat->sibling_calls;
}

/* Every platform's prologue realigns a frame whose slots ask for more
 * than its callers keep (asm/gas32.c). */
static size_t x86_max_stack_alignment(anvil_backend_t *be)
{
    (void)be;
    return ANVIL_MIR_FRAME_ALIGN_MAX;
}

static size_t x86_max_global_alignment(anvil_backend_t *be)
{
    const anvil_x86_plat_desc_t *plat = anvil_x86_get_plat_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return plat ? plat->format->max_alignment : 0;
}

static anvil_cc_t x86_local_call_convention(anvil_backend_t *be)
{
    const anvil_x86_plat_desc_t *plat = anvil_x86_get_plat_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return plat ? plat->local_cc : ANVIL_CC_DEFAULT;
}

/* Results in EAX[:EDX] or ST(0) where the platform returns small
 * aggregates in registers; arguments always travel in memory. */
static size_t x86_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return, anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS])
{
    (void)cc;
    x86_agg_plan_t plan;
    const anvil_x86_plat_desc_t *plat = anvil_x86_get_plat_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    if (!x86_classify_aggregate(plat, type, is_return, &plan) || plan.placement != X86_AGG_REGS)
        return 0;
    return anvil_agg_register_parts(plan.parts, plan.num_parts, x86_agg_target(plat), parts);
}

/* anvil_backend_ops_t.select_branchless: CMOVcc where the CPU has it (P6
 * and later), FP values in SSE2 registers (x86_select_classes), as
 * x86_select_branchless says; x87 values and, before CMOV, integers
 * branch. */
static bool x86_32_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query)
{
    anvil_cpu_features_t features = anvil_ctx_get_cpu_features(be->ctx);
    return x86_select_branchless(query, x86_select_classes(features), features);
}

const anvil_backend_ops_t anvil_backend_x86 = {
    .name = "x86",
    .arch = ANVIL_ARCH_X86,
    .init = x86_init,
    .cleanup = x86_cleanup,
    .reset = x86_reset,
    .codegen_module = x86_codegen_module,
    .codegen_func = x86_codegen_func,
    .get_arch_info = anvil_backend_arch_info,
    .build_va_arg = anvil_x86_build_va_arg,
    .build_va_copy = anvil_x86_build_va_copy,
    .build_va_copy_into = anvil_x86_build_va_copy_into,
    .param_attr_support = (1u << ANVIL_PARAM_BYVAL) | (1u << ANVIL_PARAM_SRET),
    .atomic_is_lock_free = x86_atomic_is_lock_free,
    .reloc_model_supported = x86_reloc_model_supported,
    .vector_operation_cost = x86_operation_cost,
    .preferred_vector_bytes = x86_preferred_vector_bytes,
    .widest_vector_bytes = x86_widest_vector_bytes,
    .local_call_convention = x86_local_call_convention,
    .aggregate_register_parts = x86_aggregate_register_parts,
    .sibling_calls = x86_sibling_calls,
    .max_stack_alignment = x86_max_stack_alignment,
    .max_global_alignment = x86_max_global_alignment,
    .indexed_displacement = x86_indexed_displacement,
    .shift_subtract_multiplies = x86_shift_subtract_multiplies,
    .division_cost = x86_division_cost,
    .decimal_lowering = anvil_decimal_integer_lowering,
    .select_spreads_constant_adds = x86_select_spreads_constant_adds,
    .select_branchless = x86_32_select_branchless,
    .compare_immediate = x86_32_compare_immediate,
    .operation_immediate = x86_32_operation_immediate,
    .abi_support = (1u << ANVIL_ABI_SYSV) | (1u << ANVIL_ABI_DARWIN) | (1u << ANVIL_ABI_WIN64)
};
