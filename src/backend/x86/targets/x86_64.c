#include "../x86_address.h"
#include "../../common/decimal_mir.h"
#include "../x86_64_internal.h"
#include "../x86_tuning.h"
#include "../asm/x86_sse_vector.h"

#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static anvil_error_t x64_init(anvil_backend_t *be, anvil_ctx_t *ctx)
{
    x64_backend_t *priv = calloc(1, sizeof(x64_backend_t));
    if (!priv)
        return ANVIL_ERR_NOMEM;

    anvil_strbuf_init(&priv->code);
    anvil_strbuf_init(&priv->data);
    priv->ctx = ctx;
    priv->syntax = ctx->syntax == ANVIL_SYNTAX_DEFAULT ? ANVIL_SYNTAX_GAS : ctx->syntax;

    be->priv = priv;
    return ANVIL_OK;
}

static void x64_cleanup(anvil_backend_t *be)
{
    if (!be || !be->priv)
        return;

    x64_backend_t *priv = be->priv;
    anvil_strbuf_destroy(&priv->code);
    anvil_strbuf_destroy(&priv->data);
    free(priv);
    be->priv = NULL;
}

static void x64_reset(anvil_backend_t *be)
{
    (void)be;
}

static bool x64_atomic_is_lock_free(anvil_backend_t *be, anvil_type_t *type)
{
    (void)be;
    return anvil_atomic_type_valid(type);
}

static bool x64_reloc_model_supported(anvil_backend_t *be, anvil_reloc_model_t model)
{
    const anvil_x64_abi_desc_t *desc = anvil_x64_get_abi_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return desc && (desc->reloc_models & (1u << model));
}

static anvil_reloc_model_t x64_default_reloc_model(anvil_backend_t *be)
{
    const anvil_x64_abi_desc_t *desc = anvil_x64_get_abi_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return desc ? desc->default_reloc : ANVIL_RELOC_STATIC;
}

static bool x64_sibling_calls(anvil_backend_t *be)
{
    const anvil_x64_abi_desc_t *desc = anvil_x64_get_abi_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return desc && desc->sibling_calls;
}

static size_t x64_max_stack_alignment(anvil_backend_t *be)
{
    const anvil_x64_abi_desc_t *desc = anvil_x64_get_abi_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return desc ? desc->stack_alignment : 0;
}

static size_t x64_max_global_alignment(anvil_backend_t *be)
{
    const anvil_x64_abi_desc_t *desc = anvil_x64_get_abi_desc(be->ctx ? be->ctx->abi : ANVIL_ABI_DEFAULT);
    return desc ? desc->format->max_alignment : 0;
}

/* anvil_backend_ops_t.select_branchless: CMOVcc and the SSE selects
 * (X64_SELECT_CLASSES, x86_select_branchless); x87 values branch. */
static bool x64_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query)
{
    return x86_select_branchless(query, X64_SELECT_CLASSES, anvil_ctx_get_cpu_features(be->ctx));
}

const anvil_backend_ops_t anvil_backend_x86_64 = {
    .name = "x86-64",
    .arch = ANVIL_ARCH_X86_64,
    .init = x64_init,
    .cleanup = x64_cleanup,
    .reset = x64_reset,
    .codegen_module = x64_codegen_module,
    .codegen_func = x64_codegen_func,
    .get_arch_info = anvil_backend_arch_info,
    .classify_abi_value = x64_classify_abi_value,
    .aggregate_register_parts = x64_aggregate_register_parts,
    .build_va_arg = anvil_x64_build_va_arg,
    .build_va_copy = anvil_x64_build_va_copy,
    .build_va_copy_into = anvil_x64_build_va_copy_into,
    .atomic_is_lock_free = x64_atomic_is_lock_free,
    .vector_operation_cost = x64_vector_operation_cost,
    .preferred_vector_bytes = x86_preferred_vector_bytes,
    .widest_vector_bytes = x64_widest_vector_bytes,
    .register_count = x64_register_count,
    .param_attr_support = (1u << ANVIL_PARAM_BYVAL) | (1u << ANVIL_PARAM_SRET),
    .abi_support = (1u << ANVIL_ABI_SYSV) | (1u << ANVIL_ABI_DARWIN) | (1u << ANVIL_ABI_WIN64),
    .reloc_model_supported = x64_reloc_model_supported,
    .default_reloc_model = x64_default_reloc_model,
    .indexed_displacement = x86_indexed_displacement,
    .shift_subtract_multiplies = x86_shift_subtract_multiplies,
    .division_cost = x86_division_cost,
    .decimal_lowering = anvil_decimal_integer_lowering,
    .select_spreads_constant_adds = x86_select_spreads_constant_adds,
    .select_branchless = x64_select_branchless,
    .compare_immediate = x86_64_compare_immediate,
    .operation_immediate = x86_64_operation_immediate,
    .sibling_calls = x64_sibling_calls,
    .max_stack_alignment = x64_max_stack_alignment,
    .max_global_alignment = x64_max_global_alignment,
};
