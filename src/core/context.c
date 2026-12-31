/*
 * ANVIL - Context implementation
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>


/* Architecture information table */
/* The ABIs of the GAS targets but Windows, and the conventions that name
 * the System V one there. */
#define UNIX_ABIS (ANVIL_ABI_BIT(ANVIL_ABI_DEFAULT) | ANVIL_ABI_BIT(ANVIL_ABI_SYSV) | ANVIL_ABI_BIT(ANVIL_ABI_DARWIN))
#define SYSV_SYNONYMS (ANVIL_CC_BIT(ANVIL_CC_CDECL) | ANVIL_CC_BIT(ANVIL_CC_SYSV))
/* The OS linkage of MVS and z/OS: the value lists by default (MVS naming
 * it too), the address lists on request. */
#define MVS_OS_CC_RULE                                                                                                                \
    {ANVIL_ABI_BIT(ANVIL_ABI_MVS_OS), ANVIL_CC_MVS_OS, ANVIL_CC_BIT(ANVIL_CC_MVS) | ANVIL_CC_BIT(ANVIL_CC_MVS_OS), ANVIL_CC_BIT(ANVIL_CC_MVS_OS_REF)}

static const anvil_arch_info_t arch_info_table[ANVIL_ARCH_COUNT] = {
    [ANVIL_ARCH_X86] = {
        .arch = ANVIL_ARCH_X86,
        .name = "x86",
        .ptr_size = 4,
        .addr_bits = 32,
        .word_size = 4,
        .num_gpr = 8,
        .num_fpr = 8,
        .endian = ANVIL_ENDIAN_LITTLE,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        .exact_float_features = ANVIL_FEATURE_X86_SSE2, /* x87 loads quiet a signalling NaN */
        .writes_imply_reads = true,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* base + index * 1/2/4/8 */
        .index_scales = 0x0F,
        .index_scale_access = false,
        .address_increments = 0,
        .address_increment_bytes = 0,
        .counter_branches = false,
        .syntax = ANVIL_SYNTAX_GAS,
        .loop_align = 16,
        .wide_scalar_align = 4, /* i386 SysV: four, preferring eight */
        /* WIN64 also selects the COFF platform of both x86 widths. */
        .cc_rules = {{UNIX_ABIS | ANVIL_ABI_BIT(ANVIL_ABI_WIN64), ANVIL_CC_CDECL, ANVIL_CC_BIT(ANVIL_CC_CDECL),
                       ANVIL_CC_BIT(ANVIL_CC_STDCALL) | ANVIL_CC_BIT(ANVIL_CC_FASTCALL)}}
    },
    [ANVIL_ARCH_X86_64] = {
        .arch = ANVIL_ARCH_X86_64,
        .name = "x86-64",
        .ptr_size = 8,
        .addr_bits = 64,
        .word_size = 8,
        .num_gpr = 16,
        .num_fpr = 16,
        .endian = ANVIL_ENDIAN_LITTLE,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        .exact_float_features = 0,
        .writes_imply_reads = true,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* base + index * 1/2/4/8 */
        .index_scales = 0x0F,
        .index_scale_access = false,
        .address_increments = 0,
        .address_increment_bytes = 0,
        .counter_branches = false,
        .narrow_results_zero_extended = true,
        .syntax = ANVIL_SYNTAX_GAS,
        .loop_align = 16,
        .wide_scalar_align = 8,
        .cc_rules = {{ANVIL_ABI_BIT(ANVIL_ABI_WIN64), ANVIL_CC_WIN64, ANVIL_CC_BIT(ANVIL_CC_CDECL) | ANVIL_CC_BIT(ANVIL_CC_WIN64), 0},
                     {UNIX_ABIS, ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    },
    [ANVIL_ARCH_S370] = {
        .arch = ANVIL_ARCH_S370,
        .name = "S/370",
        .ptr_size = 4,
        .addr_bits = 24,
        .word_size = 4,
        .num_gpr = 16,
        .num_fpr = 4,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_UP,
        .fp_format = ANVIL_FP_HFP,           /* IBM Hexadecimal FP only */
        .abi = ANVIL_ABI_MVS,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_HFP),
        .ieee_features = 0,
        .exact_float_features = 0,
        .writes_imply_reads = true,
        .access_fault_granularity = 2048, /* 2 KB storage-key blocks */
        /* D(X,B): an unscaled index */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = 0,
        .address_increment_bytes = 0,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_HLASM,
        .loop_align = 1,
        .wide_scalar_align = 8,
        .cc_rules = {{ANVIL_ABI_BIT(ANVIL_ABI_DEFAULT) | ANVIL_ABI_BIT(ANVIL_ABI_MVS), ANVIL_CC_MVS, ANVIL_CC_BIT(ANVIL_CC_MVS), 0},
                     MVS_OS_CC_RULE}
    },
    [ANVIL_ARCH_S370_XA] = {
        .arch = ANVIL_ARCH_S370_XA,
        .name = "S/370-XA",
        .ptr_size = 4,
        .addr_bits = 31,
        .word_size = 4,
        .num_gpr = 16,
        .num_fpr = 4,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_UP,
        .fp_format = ANVIL_FP_HFP,           /* IBM Hexadecimal FP only */
        .abi = ANVIL_ABI_MVS,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_HFP),
        .ieee_features = 0,
        .exact_float_features = 0,
        .writes_imply_reads = true,
        .access_fault_granularity = 2048, /* 2 KB storage-key blocks */
        /* D(X,B): an unscaled index */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = 0,
        .address_increment_bytes = 0,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_HLASM,
        .loop_align = 1,
        .wide_scalar_align = 8,
        .cc_rules = {{ANVIL_ABI_BIT(ANVIL_ABI_DEFAULT) | ANVIL_ABI_BIT(ANVIL_ABI_MVS), ANVIL_CC_MVS, ANVIL_CC_BIT(ANVIL_CC_MVS), 0},
                     MVS_OS_CC_RULE}
    },
    [ANVIL_ARCH_S390] = {
        .arch = ANVIL_ARCH_S390,
        .name = "S/390",
        .ptr_size = 4,
        .addr_bits = 31,
        .word_size = 4,
        .num_gpr = 16,
        .num_fpr = 16,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_UP,
        .fp_format = ANVIL_FP_HFP,           /* HFP default, some models have IEEE */
        .abi = ANVIL_ABI_MVS,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_HFP) | ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = ANVIL_FEATURE_ZARCH_BFP,
        .exact_float_features = 0,
        .writes_imply_reads = true,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* D(X,B): an unscaled index */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = 0,
        .address_increment_bytes = 0,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_HLASM,
        .loop_align = 1,
        .wide_scalar_align = 8,
        .cc_rules = {{ANVIL_ABI_BIT(ANVIL_ABI_DEFAULT) | ANVIL_ABI_BIT(ANVIL_ABI_MVS), ANVIL_CC_MVS, ANVIL_CC_BIT(ANVIL_CC_MVS), 0},
                     MVS_OS_CC_RULE}
    },
    [ANVIL_ARCH_ZARCH] = {
        .arch = ANVIL_ARCH_ZARCH,
        .name = "z/Architecture",
        .ptr_size = 8,
        .addr_bits = 64,
        .word_size = 8,
        .num_gpr = 16,
        .num_fpr = 16,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_UP,
        .fp_format = ANVIL_FP_HFP_IEEE,      /* Both HFP and IEEE 754 supported */
        .abi = ANVIL_ABI_MVS,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_HFP) | ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754) | ANVIL_FP_FORMAT_BIT(ANVIL_FP_HFP_IEEE),
        .ieee_features = ANVIL_FEATURE_ZARCH_BFP,
        .exact_float_features = 0,
        .writes_imply_reads = true,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* D(X,B): an unscaled index */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = 0,
        .address_increment_bytes = 0,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_HLASM,
        .loop_align = 1,
        .wide_scalar_align = 8,
        /* SYSV: the Linux s390x ELF ABI (GNU assembler syntax). */
        .cc_rules = {{ANVIL_ABI_BIT(ANVIL_ABI_DEFAULT) | ANVIL_ABI_BIT(ANVIL_ABI_MVS), ANVIL_CC_MVS, ANVIL_CC_BIT(ANVIL_CC_MVS), 0},
                     MVS_OS_CC_RULE,
                     {ANVIL_ABI_BIT(ANVIL_ABI_SYSV), ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    },
    [ANVIL_ARCH_PPC32] = {
        .arch = ANVIL_ARCH_PPC32,
        .name = "PowerPC 32-bit",
        .ptr_size = 4,
        .addr_bits = 32,
        .word_size = 4,
        .num_gpr = 32,
        .num_fpr = 32,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        .exact_float_features = 0,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* indexed forms unscaled; update forms */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = ANVIL_ADDRESS_PRE_INCREMENT,
        .address_increment_bytes = 8,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_GAS,
        .loop_align = 1,
        .wide_scalar_align = 8,
        .cc_rules = {{UNIX_ABIS, ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    },
    [ANVIL_ARCH_PPC64] = {
        .arch = ANVIL_ARCH_PPC64,
        .name = "PowerPC 64-bit",
        .ptr_size = 8,
        .addr_bits = 64,
        .word_size = 8,
        .num_gpr = 32,
        .num_fpr = 32,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        .exact_float_features = 0,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* indexed forms unscaled; update forms */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = ANVIL_ADDRESS_PRE_INCREMENT,
        .address_increment_bytes = 8,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_GAS,
        .loop_align = 16,
        .wide_scalar_align = 8,
        .cc_rules = {{UNIX_ABIS, ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    },
    [ANVIL_ARCH_PPC64LE] = {
        .arch = ANVIL_ARCH_PPC64LE,
        .name = "PowerPC 64-bit LE",
        .ptr_size = 8,
        .addr_bits = 64,
        .word_size = 8,
        .num_gpr = 32,
        .num_fpr = 32,
        .endian = ANVIL_ENDIAN_LITTLE,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        .exact_float_features = 0,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* indexed forms unscaled; update forms */
        .index_scales = 0x01,
        .index_scale_access = false,
        .address_increments = ANVIL_ADDRESS_PRE_INCREMENT,
        .address_increment_bytes = 8,
        .counter_branches = true,
        .syntax = ANVIL_SYNTAX_GAS,
        .loop_align = 16,
        .wide_scalar_align = 8,
        /* Before ISA 2.07 (POWER8) a little-endian access that is not
         * aligned takes an alignment interrupt. */
        .aligned_access_bytes = 8,
        .misaligned_access_features = ANVIL_FEATURE_PPC_ISA207,
        .cc_rules = {{UNIX_ABIS, ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    },
    [ANVIL_ARCH_ARM64] = {
        .arch = ANVIL_ARCH_ARM64,
        .name = "ARM64",
        .ptr_size = 8,
        .addr_bits = 64,
        .word_size = 8,
        .num_gpr = 31,
        .num_fpr = 32,
        .endian = ANVIL_ENDIAN_LITTLE,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,               /* Default to Linux, can be changed to DARWIN */
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        .exact_float_features = 0,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* register offset scaled by the access size; pre/post-index */
        .index_scales = 0x01,
        .index_scale_access = true,
        .address_increments = ANVIL_ADDRESS_PRE_INCREMENT | ANVIL_ADDRESS_POST_INCREMENT,
        .address_increment_bytes = 16,
        .counter_branches = false,
        .narrow_results_zero_extended = true,
        .syntax = ANVIL_SYNTAX_GAS,
        .loop_align = 16,
        .wide_scalar_align = 8,
        .cc_rules = {{UNIX_ABIS, ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    },
    [ANVIL_ARCH_M68K] = {
        .arch = ANVIL_ARCH_M68K,
        .name = "Motorola 68000",
        .ptr_size = 4,
        .addr_bits = 32,
        .word_size = 4,
        .num_gpr = 16,
        .num_fpr = 8,
        .endian = ANVIL_ENDIAN_BIG,
        .stack_dir = ANVIL_STACK_DOWN,
        .fp_format = ANVIL_FP_IEEE754,
        .abi = ANVIL_ABI_SYSV,
        .has_condition_codes = true,
        .has_delay_slots = false,
        .fp_formats = ANVIL_FP_FORMAT_BIT(ANVIL_FP_IEEE754),
        .ieee_features = 0,
        /* The FPU (68881 on, ColdFire's) loads into its own format and
         * quiets a signalling NaN; without one a double is a word pair. */
        .inexact_float_features = ANVIL_FEATURE_M68K_FPU,
        .access_fault_granularity = 4096, /* 4 KB pages */
        /* (d8,An,Xn): an unscaled index on every model, scaled by 2 and 4
         * where the CPU scales, by 8 where it also does (not ColdFire
         * without its FPU); (An)+ on every model, advancing by the
         * access's size. */
        .index_scales = 0x01,
        .index_scale_features = {0, ANVIL_FEATURE_M68K_SCALED_INDEX, ANVIL_FEATURE_M68K_SCALED_INDEX, ANVIL_FEATURE_M68K_SCALED_INDEX8},
        .index_scale_access = false,
        .address_increments = ANVIL_ADDRESS_POST_INCREMENT,
        .address_increment_bytes = 8,
        .counter_branches = false,
        .syntax = ANVIL_SYNTAX_GAS,
        /* The m68k SysV psABI aligns every scalar wider than a byte to 2: the
         * 64-bit ones (wide_scalar_align, which every row states) and the cap
         * on the others. */
        .wide_scalar_align = 2,
        .max_scalar_align = 2,
        /* The 68000, 68010 and CPU32 raise an address error on a word or
         * long access at an odd address; at an even one either is fine. */
        .aligned_access_bytes = 2,
        .misaligned_access_features = ANVIL_FEATURE_M68K_UNALIGNED,
        .cc_rules = {{UNIX_ABIS, ANVIL_CC_SYSV, SYSV_SYNONYMS, 0}}
    }
};

static anvil_layout_entry_t layout_entry(size_t size, size_t abi,
                                          size_t preferred)
{
    anvil_layout_entry_t entry = { size, abi, preferred };
    return entry;
}

static anvil_data_layout_t data_layout_for(anvil_arch_t arch, anvil_abi_t abi)
{
    const size_t ptr = (size_t)arch_info_table[arch].ptr_size;
    anvil_data_layout_t dl;
    memset(&dl, 0, sizeof(dl));
    dl.pointer = layout_entry(ptr, ptr, ptr);
    dl.i1 = layout_entry(1, 1, 1);
    dl.i8 = layout_entry(1, 1, 1);
    dl.i16 = layout_entry(2, 2, 2);
    dl.i32 = layout_entry(4, 4, 4);
    dl.f32 = layout_entry(4, 4, 4);
    dl.i64 = layout_entry(8, 8, 8);
    dl.f64 = layout_entry(8, 8, 8);
    dl.aggregate_abi_align = 1;
    dl.aggregate_preferred_align = ptr;

    dl.i64.abi_align = arch_info_table[arch].wide_scalar_align;
    dl.f64.abi_align = arch_info_table[arch].wide_scalar_align;
    size_t cap = arch_info_table[arch].max_scalar_align;
    anvil_layout_entry_t *scalars[] = {&dl.pointer, &dl.i16, &dl.i32, &dl.f32, &dl.i64, &dl.f64};
    for (size_t i = 0; cap && i < sizeof(scalars) / sizeof(scalars[0]); i++)
        if (scalars[i]->abi_align > cap)
            scalars[i]->abi_align = cap;
    (void)abi;
    return dl;
}

anvil_ctx_t *anvil_ctx_create(void)
{
    anvil_ctx_t *ctx = calloc(1, sizeof(anvil_ctx_t));
    if (!ctx) return NULL;

    ctx->arch = ANVIL_ARCH_NONE;
    ctx->output = ANVIL_OUTPUT_ASM;
    ctx->syntax = ANVIL_SYNTAX_DEFAULT;
    ctx->abi = ANVIL_ABI_DEFAULT;
    ctx->fp_format = ANVIL_FP_UNSPECIFIED;
    ctx->cpu_model = ANVIL_CPU_GENERIC;

    anvil_init_backends();
    return ctx;
}

anvil_ctx_t *anvil_ctx_create_for_target(anvil_arch_t arch, anvil_error_t *error)
{
    anvil_error_t result = ANVIL_OK;
    anvil_ctx_t *ctx = anvil_ctx_create();
    if (!ctx)
        result = ANVIL_ERR_NOMEM;
    else if ((result = anvil_ctx_set_target(ctx, arch)) != ANVIL_OK) {
        anvil_ctx_destroy(ctx);
        ctx = NULL;
    }
    if (error)
        *error = result;
    return ctx;
}

void anvil_ctx_destroy(anvil_ctx_t *ctx)
{
    if (!ctx) return;
    
    /* Reset backend state FIRST (while IR values are still valid)
     * This clears any cached pointers to anvil_value_t in stack_slots/strings */
    if (ctx->backend) {
        if (ctx->backend->ops && ctx->backend->ops->reset) {
            ctx->backend->ops->reset(ctx->backend);
        }
    }
    
    /* Destroy all modules (frees all IR values) */
    anvil_module_t *mod = ctx->modules;
    while (mod) {
        anvil_module_t *next = mod->next;
        anvil_module_destroy(mod);
        mod = next;
    }
    
    /* Cleanup backend (now safe - no dangling pointers) */
    if (ctx->backend) {
        if (ctx->backend->ops && ctx->backend->ops->cleanup) {
            ctx->backend->ops->cleanup(ctx->backend);
        }
        free(ctx->backend);
    }
    
    /* Cleanup pass manager */
    if (ctx->pass_manager) {
        anvil_pass_manager_destroy(ctx->pass_manager);
    }

    /* Allocation registries outlive CFG topology and module unlinking. */
    anvil_func_free_all(ctx);
    anvil_ir_free_all(ctx);
    anvil_value_free_all(ctx);

    while (ctx->alias_classes) {
        anvil_alias_class_t *next = ctx->alias_classes->next;
        free(ctx->alias_classes->name);
        free(ctx->alias_classes);
        ctx->alias_classes = next;
    }

    /* Module tombstones are referenced only by the objects freed above. */
    while (ctx->destroyed_modules) {
        anvil_module_t *next = ctx->destroyed_modules->next;
        free(ctx->destroyed_modules);
        ctx->destroyed_modules = next;
    }

    /* Free every type registered against this context. */
    anvil_type_t *type = ctx->types;
    while (type) {
        anvil_type_t *next = type->ctx_next;
        anvil_type_free(type);
        type = next;
    }

    free(ctx->named_struct_buckets);

    free(ctx);
}

anvil_error_t anvil_ctx_set_target(anvil_ctx_t *ctx, anvil_arch_t arch)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if ((unsigned)arch >= (unsigned)ANVIL_ARCH_COUNT) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "Unknown architecture %d", (int)arch);
        return ANVIL_ERR_INVALID_ARG;
    }

    if (ctx->target_configured && ctx->arch == arch && ctx->backend)
        return ANVIL_OK;
    if (ctx->target_frozen || ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "Target is frozen; create a new context for another target");
        return ANVIL_ERR_INVALID_OP;
    }

    /* Construct the replacement backend against a complete candidate target
     * state, but retain the old backend and restore every field on failure. */
    anvil_arch_t old_arch = ctx->arch;
    anvil_fp_format_t old_fp = ctx->fp_format;
    anvil_abi_t old_abi = ctx->abi;
    anvil_cpu_model_t old_cpu = ctx->cpu_model;
    anvil_cpu_features_t old_features = ctx->cpu_features;
    anvil_cpu_features_t old_enabled = ctx->features_enabled;
    anvil_cpu_features_t old_disabled = ctx->features_disabled;
    anvil_data_layout_t old_layout = ctx->data_layout;
    anvil_backend_t *old_backend = ctx->backend;
    anvil_type_t *old_types = ctx->types;
    anvil_type_t *old_type_void = ctx->type_void;
    anvil_type_t *old_type_i1 = ctx->type_i1;
    anvil_type_t *old_type_i8 = ctx->type_i8;
    anvil_type_t *old_type_i16 = ctx->type_i16;
    anvil_type_t *old_type_i32 = ctx->type_i32;
    anvil_type_t *old_type_i64 = ctx->type_i64;
    anvil_type_t *old_type_u8 = ctx->type_u8;
    anvil_type_t *old_type_u16 = ctx->type_u16;
    anvil_type_t *old_type_u32 = ctx->type_u32;
    anvil_type_t *old_type_u64 = ctx->type_u64;
    anvil_type_t *old_type_f32 = ctx->type_f32;
    anvil_type_t *old_type_f64 = ctx->type_f64;
    anvil_type_t *old_type_ptr_i8 = ctx->type_ptr_i8;
    anvil_type_t *old_type_ptr_void = ctx->type_ptr_void;

    ctx->arch = arch;
    ctx->fp_format = arch_info_table[arch].fp_format;
    ctx->abi = arch_info_table[arch].abi;
    ctx->data_layout = data_layout_for(arch, ctx->abi);
    ctx->cpu_model = anvil_arch_default_cpu(arch);
    ctx->features_enabled = 0;
    ctx->features_disabled = 0;
    anvil_update_cpu_features(ctx);

    anvil_ctx_clear_error(ctx);
    anvil_backend_t *new_backend = anvil_get_backend(ctx, arch);
    if (!new_backend) {
        ctx->arch = old_arch;
        ctx->fp_format = old_fp;
        ctx->abi = old_abi;
        ctx->cpu_model = old_cpu;
        ctx->cpu_features = old_features;
        ctx->features_enabled = old_enabled;
        ctx->features_disabled = old_disabled;
        ctx->data_layout = old_layout;
        ctx->backend = old_backend;
        anvil_error_t error = ctx->last_error == ANVIL_OK
                                  ? ANVIL_ERR_NO_BACKEND : ctx->last_error;
        if (error == ANVIL_ERR_NO_BACKEND)
            anvil_set_error(ctx, error,
                            "No backend available for architecture %s",
                            arch_info_table[arch].name);
        return error;
    }

    ctx->backend = new_backend;
    anvil_type_init_sizes(ctx);
    if (!ctx->type_void || !ctx->type_i1 || !ctx->type_i8 || !ctx->type_i16 ||
        !ctx->type_i32 || !ctx->type_i64 || !ctx->type_u8 ||
        !ctx->type_u16 || !ctx->type_u32 || !ctx->type_u64 ||
        !ctx->type_f32 || !ctx->type_f64 || !ctx->type_ptr_i8 ||
        !ctx->type_ptr_void) {
        if (new_backend->ops && new_backend->ops->cleanup)
            new_backend->ops->cleanup(new_backend);
        free(new_backend);
        while (ctx->types != old_types) {
            anvil_type_t *failed_type = ctx->types;
            ctx->types = failed_type->ctx_next;
            anvil_type_free(failed_type);
        }
        ctx->type_void = old_type_void;
        ctx->type_i1 = old_type_i1;
        ctx->type_i8 = old_type_i8;
        ctx->type_i16 = old_type_i16;
        ctx->type_i32 = old_type_i32;
        ctx->type_i64 = old_type_i64;
        ctx->type_u8 = old_type_u8;
        ctx->type_u16 = old_type_u16;
        ctx->type_u32 = old_type_u32;
        ctx->type_u64 = old_type_u64;
        ctx->type_f32 = old_type_f32;
        ctx->type_f64 = old_type_f64;
        ctx->type_ptr_i8 = old_type_ptr_i8;
        ctx->type_ptr_void = old_type_ptr_void;
        ctx->arch = old_arch;
        ctx->fp_format = old_fp;
        ctx->abi = old_abi;
        ctx->cpu_model = old_cpu;
        ctx->cpu_features = old_features;
        ctx->features_enabled = old_enabled;
        ctx->features_disabled = old_disabled;
        ctx->data_layout = old_layout;
        ctx->backend = old_backend;
        anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                        "Out of memory initializing target types");
        return ANVIL_ERR_NOMEM;
    }

    if (old_backend) {
        anvil_cpu_model_t new_cpu = ctx->cpu_model;
        anvil_cpu_features_t new_features = ctx->cpu_features;
        anvil_data_layout_t new_layout = ctx->data_layout;
        anvil_fp_format_t new_fp = ctx->fp_format;
        anvil_abi_t new_abi = ctx->abi;
        ctx->arch = old_arch;
        ctx->fp_format = old_fp;
        ctx->abi = old_abi;
        ctx->cpu_model = old_cpu;
        ctx->cpu_features = old_features;
        ctx->features_enabled = old_enabled;
        ctx->features_disabled = old_disabled;
        ctx->data_layout = old_layout;
        ctx->backend = old_backend;
        if (old_backend->ops && old_backend->ops->reset)
            old_backend->ops->reset(old_backend);
        if (old_backend->ops && old_backend->ops->cleanup)
            old_backend->ops->cleanup(old_backend);
        free(old_backend);
        ctx->arch = arch;
        ctx->fp_format = new_fp;
        ctx->abi = new_abi;
        ctx->cpu_model = new_cpu;
        ctx->cpu_features = new_features;
        ctx->features_enabled = 0;
        ctx->features_disabled = 0;
        ctx->data_layout = new_layout;
        ctx->backend = new_backend;
    }
    ctx->target_configured = true;
    return ANVIL_OK;
}

void anvil_ctx_freeze_target(anvil_ctx_t *ctx)
{
    if (ctx && ctx->target_configured) ctx->target_frozen = true;
}

const anvil_data_layout_t *anvil_ctx_get_data_layout(const anvil_ctx_t *ctx)
{
    return ctx && ctx->target_configured ? &ctx->data_layout : NULL;
}

anvil_error_t anvil_ctx_set_output(anvil_ctx_t *ctx, anvil_output_t output)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if (output != ANVIL_OUTPUT_ASM) {
        return ANVIL_ERR_INVALID_ARG;
    }
    ctx->output = output;
    return ANVIL_OK;
}

anvil_arch_t anvil_ctx_get_target(anvil_ctx_t *ctx)
{
    return ctx ? ctx->arch : ANVIL_ARCH_NONE;
}

bool anvil_ctx_has_target(const anvil_ctx_t *ctx)
{
    return ctx && ctx->target_configured && ctx->arch != ANVIL_ARCH_NONE &&
           ctx->backend != NULL;
}

/* The syntax the configured target prints under `abi`. */
static anvil_syntax_t ctx_abi_syntax(const anvil_ctx_t *ctx, anvil_abi_t abi)
{
    const anvil_backend_ops_t *ops = ctx->backend ? ctx->backend->ops : NULL;
    if (abi == ANVIL_ABI_DEFAULT)
        abi = arch_info_table[ctx->arch].abi;
    return ops && ops->abi_syntax ? ops->abi_syntax(ctx->backend, abi) : arch_info_table[ctx->arch].syntax;
}

anvil_error_t anvil_ctx_set_syntax(anvil_ctx_t *ctx, anvil_syntax_t syntax)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if ((unsigned)syntax > (unsigned)ANVIL_SYNTAX_GAS) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Unknown assembly syntax");
        return ANVIL_ERR_INVALID_ARG;
    }
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before setting assembly syntax");
        return ANVIL_ERR_NO_TARGET;
    }
    if (syntax != ANVIL_SYNTAX_DEFAULT && syntax != ctx_abi_syntax(ctx, ctx->abi)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Assembly syntax is not supported by the selected target");
        return ANVIL_ERR_INVALID_ARG;
    }
    ctx->syntax = syntax;
    if (ctx->backend) {
        ctx->backend->syntax = syntax;
    }
    return ANVIL_OK;
}

/* The model the current ABI's platform assumes (the backend's
 * default_cpu), else the architecture's. */
static anvil_cpu_model_t ctx_default_cpu(anvil_ctx_t *ctx)
{
    const anvil_backend_ops_t *ops = ctx->backend ? ctx->backend->ops : NULL;
    anvil_cpu_model_t cpu = ops && ops->default_cpu ? ops->default_cpu(ctx->backend) : ANVIL_CPU_GENERIC;
    return cpu != ANVIL_CPU_GENERIC ? cpu : anvil_arch_default_cpu(ctx->arch);
}

anvil_error_t anvil_ctx_set_abi(anvil_ctx_t *ctx, anvil_abi_t abi)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if ((unsigned)abi >= ANVIL_ABI_COUNT) {
        return ANVIL_ERR_INVALID_ARG;
    }
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before setting the ABI");
        return ANVIL_ERR_NO_TARGET;
    }
    if (abi == ANVIL_ABI_DEFAULT)
        abi = arch_info_table[ctx->arch].abi;
    if (ctx->target_frozen && ctx->abi != abi) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "Target ABI is frozen by existing IR/types");
        return ANVIL_ERR_INVALID_OP;
    }
    if (ctx->backend && ctx->backend->ops && ctx->backend->ops->abi_support &&
        !(ctx->backend->ops->abi_support & (1u << abi))) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "The %s backend does not implement the requested ABI",
                        ctx->backend->ops->name ? ctx->backend->ops->name : "selected");
        return ANVIL_ERR_INVALID_ARG;
    }
    if (ctx->syntax != ANVIL_SYNTAX_DEFAULT && ctx->syntax != ctx_abi_syntax(ctx, abi)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "The selected assembly syntax is not printed under the requested ABI; select the ABI first");
        return ANVIL_ERR_INVALID_ARG;
    }
    /* A context still on the old ABI's default model moves to the new
     * one's; a model the client chose stays. */
    anvil_cpu_model_t old_default = ctx_default_cpu(ctx);
    ctx->abi = abi;
    ctx->data_layout = data_layout_for(ctx->arch, abi);
    anvil_type_init_sizes(ctx);
    if (ctx->cpu_model == old_default) {
        ctx->cpu_model = ctx_default_cpu(ctx);
        anvil_update_cpu_features(ctx);
    }
    return ANVIL_OK;
}

anvil_abi_t anvil_ctx_get_abi(anvil_ctx_t *ctx)
{
    if (!ctx) return ANVIL_ABI_DEFAULT;
    return ctx->abi;
}

anvil_error_t anvil_ctx_set_reloc_model(anvil_ctx_t *ctx, anvil_reloc_model_t model)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if ((unsigned)model > (unsigned)ANVIL_RELOC_PIC)
        return ANVIL_ERR_INVALID_ARG;
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET, "Select a target before setting the relocation model");
        return ANVIL_ERR_NO_TARGET;
    }
    const anvil_backend_ops_t *ops = ctx->backend ? ctx->backend->ops : NULL;
    if (model != ANVIL_RELOC_DEFAULT && model != ANVIL_RELOC_STATIC &&
        (!ops || !ops->reloc_model_supported || !ops->reloc_model_supported(ctx->backend, model))) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "The %s backend cannot produce the requested relocation model for this ABI",
                        ops && ops->name ? ops->name : "selected");
        return ANVIL_ERR_INVALID_ARG;
    }
    ctx->reloc_model = model;
    return ANVIL_OK;
}

anvil_error_t anvil_ctx_set_vector_width_limit(anvil_ctx_t *ctx, size_t bytes)
{
    if (!ctx || (bytes & (bytes - 1)))
        return ANVIL_ERR_INVALID_ARG;
    ctx->vector_width_limit = bytes;
    return ANVIL_OK;
}

size_t anvil_ctx_get_vector_width_limit(anvil_ctx_t *ctx)
{
    return ctx ? ctx->vector_width_limit : 0;
}

anvil_error_t anvil_ctx_set_scheduling(anvil_ctx_t *ctx, anvil_schedule_mode_t mode)
{
    if (!ctx || (mode != ANVIL_SCHEDULE_DEFAULT && mode != ANVIL_SCHEDULE_OFF && mode != ANVIL_SCHEDULE_ALWAYS))
        return ANVIL_ERR_INVALID_ARG;
    ctx->schedule_mode = mode;
    return ANVIL_OK;
}

anvil_schedule_mode_t anvil_ctx_get_scheduling(anvil_ctx_t *ctx)
{
    return ctx ? ctx->schedule_mode : ANVIL_SCHEDULE_DEFAULT;
}

const anvil_sched_model_t *anvil_ctx_schedule_model(anvil_ctx_t *ctx)
{
    if (!ctx || ctx->schedule_mode == ANVIL_SCHEDULE_OFF)
        return NULL;
    const anvil_sched_model_t *model = anvil_cpu_sched_model(ctx->cpu_model);
    if (!model || ctx->schedule_mode == ANVIL_SCHEDULE_ALWAYS)
        return model;
    return model->in_order && ctx->opt_level >= ANVIL_OPT_STANDARD ? model : NULL;
}

anvil_reloc_model_t anvil_ctx_get_reloc_model(anvil_ctx_t *ctx)
{
    if (!ctx) return ANVIL_RELOC_STATIC;
    if (ctx->reloc_model != ANVIL_RELOC_DEFAULT)
        return ctx->reloc_model;
    const anvil_backend_ops_t *ops = ctx->backend ? ctx->backend->ops : NULL;
    return ops && ops->default_reloc_model ? ops->default_reloc_model(ctx->backend) : ANVIL_RELOC_STATIC;
}

/* The linkage of `symbol` (a global or function, or an address of one) and
 * whether the module defines it; false for anything else. */
static bool symbol_linkage(const anvil_value_t *symbol, anvil_linkage_t *linkage, bool *defined)
{
    if (symbol && symbol->kind == ANVIL_VAL_CONST_SYMBOL_ADDR)
        symbol = symbol->data.reloc.symbol;
    if (symbol && symbol->kind == ANVIL_VAL_GLOBAL) {
        *linkage = symbol->data.global.linkage;
        *defined = !symbol->data.global.is_declaration;
        return true;
    }
    if (symbol && symbol->kind == ANVIL_VAL_FUNC && symbol->data.func) {
        *linkage = symbol->data.func->linkage;
        *defined = !symbol->data.func->is_declaration;
        return true;
    }
    return false;
}

bool anvil_symbol_uses_got(anvil_ctx_t *ctx, const anvil_value_t *symbol)
{
    anvil_linkage_t linkage;
    bool defined;
    if (!ctx || !symbol_linkage(symbol, &linkage, &defined))
        return false;
    if (linkage == ANVIL_LINK_INTERNAL)
        return false;
    switch (anvil_ctx_get_reloc_model(ctx)) {
    case ANVIL_RELOC_PIC:
        return true;
    case ANVIL_RELOC_PIE:
        return !defined || linkage == ANVIL_LINK_WEAK;
    default:
        return false;
    }
}

bool anvil_symbol_binds_locally(anvil_ctx_t *ctx, const anvil_value_t *symbol)
{
    anvil_linkage_t linkage;
    bool defined;
    return symbol_linkage(symbol, &linkage, &defined) && defined && (linkage == ANVIL_LINK_INTERNAL || linkage == ANVIL_LINK_EXTERNAL) &&
           !anvil_symbol_uses_got(ctx, symbol);
}

/* Why `format` is not usable on the selected architecture with `features`,
 * or NULL: the architecture descriptor lists the formats it offers and the
 * CPU features the IEEE formats need (S/390 BFP arrived with the G5). */
static const char *anvil_fp_format_problem(anvil_ctx_t *ctx, anvil_fp_format_t format, anvil_cpu_features_t features)
{
    const anvil_arch_info_t *info = &arch_info_table[ctx->arch];
    if (!(info->fp_formats & ANVIL_FP_FORMAT_BIT(format)))
        return "the architecture does not offer this floating-point format";
    if (anvil_fp_format_is_ieee(format) && (features & info->ieee_features) != info->ieee_features)
        return "IEEE floating point needs a CPU model with binary floating point";
    return NULL;
}

anvil_error_t anvil_ctx_set_fp_environment_access(anvil_ctx_t *ctx, bool accessed)
{
    if (!ctx)
        return ANVIL_ERR_INVALID_ARG;
    ctx->fp_environment_accessed = accessed;
    return ANVIL_OK;
}

anvil_error_t anvil_ctx_set_fp_format(anvil_ctx_t *ctx, anvil_fp_format_t fp_format)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if (fp_format != ANVIL_FP_IEEE754 && fp_format != ANVIL_FP_HFP &&
        fp_format != ANVIL_FP_HFP_IEEE) {
        return ANVIL_ERR_INVALID_ARG;
    }
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before setting the floating-point format");
        return ANVIL_ERR_NO_TARGET;
    }
    
    const char *problem = anvil_fp_format_problem(ctx, fp_format, ctx->cpu_features);
    if (problem) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "%s", problem);
        return ANVIL_ERR_INVALID_ARG;
    }

    ctx->fp_format = fp_format;
    return ANVIL_OK;
}

anvil_fp_format_t anvil_ctx_get_fp_format(anvil_ctx_t *ctx)
{
    if (!ctx || !ctx->target_configured) return ANVIL_FP_UNSPECIFIED;
    return ctx->fp_format;
}

uint64_t anvil_fp_ieee_bits(double value, size_t size)
{
    if (size == sizeof(float)) {
        float single = (float)value;
        uint32_t word;
        memcpy(&word, &single, sizeof word);
        return word;
    }
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

double anvil_fp_ieee_value(uint64_t bits, size_t size)
{
    if (size == sizeof(float)) {
        uint32_t word = (uint32_t)bits;
        float single;
        memcpy(&single, &word, sizeof single);
        return single;
    }
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

/* HFP: sign, an excess-64 base-16 exponent and a fraction 0.F of 24 or 56
 * bits. */
enum { HFP_BIAS = 64, HFP_EXPONENT_MAX = 127, HFP_EXPONENT_MASK = 0x7F, HEX_DIGIT_BITS = 4 };

/* The magnitude is brought into [1/16, 1) by powers of 16 (exact);
 * scaled by 2^bits its integer part is exact in a double (2^56 times a
 * double of at least 1/16 is an integer), and what remains decides the
 * rounding. */
bool anvil_fp_hfp_bits(double value, size_t size, uint64_t *bits)
{
    unsigned fraction_bits = size == 4 ? ANVIL_HFP_SHORT_FRACTION_BITS : ANVIL_HFP_LONG_FRACTION_BITS;
    if (value == 0.0) {
        *bits = 0;
        return true;
    }
    if (!isfinite(value))
        return false;
    uint64_t sign = value < 0;
    double magnitude = value < 0 ? -value : value;
    int exponent = HFP_BIAS;
    while (magnitude >= 1.0) {
        magnitude /= 16.0;
        exponent++;
    }
    while (magnitude < 1.0 / 16.0) {
        magnitude *= 16.0;
        exponent--;
    }
    double scaled = magnitude * (double)(UINT64_C(1) << fraction_bits);
    uint64_t fraction = (uint64_t)scaled;
    if (scaled - (double)fraction >= 0.5)
        fraction++;
    if (fraction >> fraction_bits) {
        fraction >>= HEX_DIGIT_BITS;
        exponent++;
    }
    /* Past the smallest magnitude HFP's true zero, as the hardware gives an underflow with the exponent-underflow mask
     * off. */
    if (exponent < 0) {
        *bits = 0;
        return true;
    }
    if (exponent > HFP_EXPONENT_MAX)
        return false;
    *bits = (sign << (size * 8 - 1)) | ((uint64_t)exponent << fraction_bits) | fraction;
    return true;
}

uint64_t anvil_fp_hfp_constant_bits(double value, size_t size)
{
    uint64_t bits;
    if (anvil_fp_hfp_bits(value, size, &bits))
        return bits;
    /* HFP has no infinities or NaNs, nor magnitudes past 16^63: the
     * largest magnitude, every bit below the sign (NaN as positive). */
    uint64_t sign = UINT64_C(1) << (size * CHAR_BIT - 1);
    uint64_t max = sign - 1;
    return value < 0 ? (max | sign) : max;
}

/* HFP's value: (-1)^sign 0.F 16^(exponent - 64).  Exact in a double for a
 * short image and for a long one of at most 53 significant bits, which is
 * every image a double rounds to; a wider long fraction (such as the
 * largest magnitude) rounds to the nearest double. */
double anvil_fp_hfp_value(uint64_t bits, size_t size)
{
    unsigned fraction_bits = size == 4 ? ANVIL_HFP_SHORT_FRACTION_BITS : ANVIL_HFP_LONG_FRACTION_BITS;
    uint64_t fraction = bits & ((UINT64_C(1) << fraction_bits) - 1);
    int exponent = (int)((bits >> fraction_bits) & HFP_EXPONENT_MASK) - HFP_BIAS;
    double magnitude = ldexp((double)fraction, exponent * HEX_DIGIT_BITS - (int)fraction_bits);
    return (bits >> (size * CHAR_BIT - 1)) & 1 ? -magnitude : magnitude;
}

uint64_t anvil_fp_format_bits(anvil_fp_format_t format, double value, size_t size)
{
    return anvil_fp_format_is_ieee(format) ? anvil_fp_ieee_bits(value, size) : anvil_fp_hfp_constant_bits(value, size);
}

double anvil_fp_format_value(anvil_fp_format_t format, uint64_t bits, size_t size)
{
    return anvil_fp_format_is_ieee(format) ? anvil_fp_ieee_value(bits, size) : anvil_fp_hfp_value(bits, size);
}

/* IEEE 754 binary32 exponent field, all ones for an infinity or a NaN. */
enum { IEEE_SINGLE_FRACTION_BITS = 23, IEEE_SINGLE_EXPONENT_MASK = 0xFF };

bool anvil_ctx_float_fits(anvil_ctx_t *ctx, double value, size_t size)
{
    if (!ctx || !ctx->target_configured || (size != 4 && size != 8))
        return false;
    uint64_t bits;
    if (!anvil_fp_format_is_ieee(ctx->fp_format))
        return anvil_fp_hfp_bits(value, size, &bits);
    if (size == 8 || !isfinite(value))
        return true;
    bits = anvil_fp_ieee_bits(value, size);
    return ((bits >> IEEE_SINGLE_FRACTION_BITS) & IEEE_SINGLE_EXPONENT_MASK) != IEEE_SINGLE_EXPONENT_MASK;
}

double anvil_ctx_round_float(anvil_ctx_t *ctx, double value, size_t size)
{
    anvil_fp_format_t format = anvil_ctx_constant_fp_format(ctx);
    if (size != 4 && size != 8)
        return value;
    return anvil_fp_format_value(format, anvil_fp_format_bits(format, value, size), size);
}

anvil_error_t anvil_ctx_encode_float(anvil_ctx_t *ctx, double value, size_t size, unsigned char *out)
{
    if (!ctx || !out)
        return ANVIL_ERR_INVALID_ARG;
    if (size != 4 && size != 8) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "A floating-point number takes 4 or 8 bytes");
        return ANVIL_ERR_INVALID_ARG;
    }
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET, "Select a target before encoding a floating-point number");
        return ANVIL_ERR_NO_TARGET;
    }
    uint64_t bits = anvil_fp_format_bits(ctx->fp_format, value, size);
    bool big = arch_info_table[ctx->arch].endian == ANVIL_ENDIAN_BIG;
    for (size_t i = 0; i < size; i++)
        out[i] = (unsigned char)(bits >> (8 * (big ? size - 1 - i : i)));
    return ANVIL_OK;
}

const anvil_arch_info_t *anvil_ctx_get_arch_info(anvil_ctx_t *ctx)
{
    if (!ctx || !ctx->target_configured) return NULL;
    if (!ctx->arch_info_valid || ctx->arch_info_arch != ctx->arch || ctx->arch_info_features != ctx->cpu_features) {
        anvil_arch_info_t info = arch_info_table[ctx->arch];
        for (unsigned log2 = 0; log2 < 4; log2++)
            if (anvil_arch_index_scale_folds(&arch_info_table[ctx->arch], ctx->cpu_features, 1u << log2))
                info.index_scales |= (uint8_t)(1u << log2);
        anvil_cpu_features_t misaligned = info.misaligned_access_features;
        if (misaligned && (ctx->cpu_features & misaligned) == misaligned)
            info.aligned_access_bytes = 0;
        if (ctx->test_aligned_access_bytes)
            info.aligned_access_bytes = ctx->test_aligned_access_bytes;
        ctx->arch_info = info;
        ctx->arch_info_arch = ctx->arch;
        ctx->arch_info_features = ctx->cpu_features;
        ctx->arch_info_valid = true;
    }
    return &ctx->arch_info;
}

bool anvil_arch_index_scale_folds(const anvil_arch_info_t *info, anvil_cpu_features_t features, unsigned scale)
{
    unsigned log2 = scale == 1 ? 0 : scale == 2 ? 1 : scale == 4 ? 2 : scale == 8 ? 3 : 4;
    if (!info || log2 > 3)
        return false;
    anvil_cpu_features_t needed = info->index_scale_features[log2];
    return ((info->index_scales >> log2) & 1) || (needed && (features & needed) == needed);
}

const anvil_arch_info_t *anvil_arch_get_info(anvil_arch_t arch)
{
    if ((unsigned)arch >= (unsigned)ANVIL_ARCH_COUNT) return NULL;
    return &arch_info_table[arch];
}

const anvil_arch_info_t *anvil_backend_arch_info(anvil_backend_t *be)
{
    if (!be || !be->ops)
        return NULL;
    /* The context's answer, for its CPU (anvil_ctx_get_arch_info), once its target is configured. */
    const anvil_arch_info_t *info = be->ctx && be->ctx->arch == be->ops->arch ? anvil_ctx_get_arch_info(be->ctx) : NULL;
    return info ? info : anvil_arch_get_info(be->ops->arch);
}

const char *anvil_ctx_get_error(anvil_ctx_t *ctx)
{
    if (!ctx) return "Invalid context";
    return ctx->error_msg;
}

const char *anvil_error_string(anvil_error_t error)
{
    switch (error) {
    case ANVIL_OK:
        return "success";
    case ANVIL_ERR_NOMEM:
        return "out of memory";
    case ANVIL_ERR_INVALID_ARG:
        return "invalid argument";
    case ANVIL_ERR_INVALID_TYPE:
        return "invalid or mismatched type";
    case ANVIL_ERR_INVALID_OP:
        return "invalid operation";
    case ANVIL_ERR_NO_TARGET:
        return "no target set";
    case ANVIL_ERR_NO_BACKEND:
        return "no backend for the target architecture";
    case ANVIL_ERR_CODEGEN:
        return "code generation error";
    case ANVIL_ERR_IO:
        return "I/O error";
    }
    return "unknown error";
}

anvil_error_t anvil_ctx_get_last_error(anvil_ctx_t *ctx)
{
    return ctx ? ctx->last_error : ANVIL_ERR_INVALID_ARG;
}

void anvil_ctx_clear_error(anvil_ctx_t *ctx)
{
    if (!ctx) return;
    ctx->last_error = ANVIL_OK;
    ctx->error_msg[0] = '\0';
}

bool anvil_symbol_char(char c, bool first)
{
    bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
    return letter || c == '_' || (!first && (c == '.' || c == '$' || (c >= '0' && c <= '9')));
}

/* The length of the well-formed UTF-8 sequence of U+0080 or above at `c`
 * (Unicode's table 3-7: no overlong form, no surrogate, nothing past
 * U+10FFFF), or 0. */
static size_t symbol_utf8_length(const unsigned char *c)
{
    size_t length = c[0] >= 0xC2 && c[0] <= 0xDF ? 2 : c[0] >= 0xE0 && c[0] <= 0xEF ? 3 : c[0] >= 0xF0 && c[0] <= 0xF4 ? 4 : 0;
    unsigned char low = c[0] == 0xE0 ? 0xA0 : c[0] == 0xF0 ? 0x90 : 0x80;
    unsigned char high = c[0] == 0xED ? 0x9F : c[0] == 0xF4 ? 0x8F : 0xBF;
    if (length && (c[1] < low || c[1] > high))
        return 0;
    for (size_t i = 2; i < length; i++) {
        if (c[i] < 0x80 || c[i] > 0xBF)
            return 0;
    }
    return length;
}

bool anvil_symbol_name_check(anvil_ctx_t *ctx, const char *what, const char *name)
{
    bool valid = name && *name;
    for (const char *c = name; valid && *c;) {
        size_t extended = (unsigned char)*c >= 0x80 ? symbol_utf8_length((const unsigned char *)c) : 0;
        valid = extended || anvil_symbol_char(*c, c == name);
        c += extended ? extended : 1;
    }
    if (!valid)
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "%s name '%s' is not an assembler symbol (a letter, '_' or a UTF-8 character of U+0080 and above, then those, digits, '.', '$')", what,
                        name ? name : "");
    return valid;
}

void anvil_set_error(anvil_ctx_t *ctx, anvil_error_t err, const char *fmt, ...)
{
    if (!ctx) return;
    
    ctx->last_error = err;
    
    va_list args;
    va_start(args, fmt);
    vsnprintf(ctx->error_msg, sizeof(ctx->error_msg), fmt, args);
    va_end(args);
}

void anvil_set_error_with_cause(anvil_ctx_t *ctx, anvil_error_t err, const char *fmt, ...)
{
    if (!ctx)
        return;
    char cause[sizeof(ctx->error_msg)];
    snprintf(cause, sizeof(cause), "%s", ctx->last_error != ANVIL_OK ? ctx->error_msg : "");
    va_list args;
    va_start(args, fmt);
    vsnprintf(ctx->error_msg, sizeof(ctx->error_msg), fmt, args);
    va_end(args);
    size_t length = strlen(ctx->error_msg);
    for (const char *c = cause[0] ? ": " : ""; *c && length + 1 < sizeof(ctx->error_msg); c++)
        ctx->error_msg[length++] = *c;
    for (const char *c = cause; *c && length + 1 < sizeof(ctx->error_msg); c++)
        ctx->error_msg[length++] = *c;
    ctx->error_msg[length] = '\0';
    ctx->last_error = err;
}

bool anvil_set_insert_point(anvil_ctx_t *ctx, anvil_block_t *block)
{
    if (!ctx) return false;
    if (!block) {
        ctx->insert_block = NULL;
        ctx->insert_point = NULL;
        return true;
    }
    if (!block->owner_module || block->owner_module->ctx != ctx ||
        !block->parent || block->parent->parent != block->owner_module) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                        "Insertion block is destroyed or belongs to another context");
        return false;
    }
    bool live = false;
    for (anvil_block_t *candidate = block->parent->blocks; candidate;
         candidate = candidate->next) {
        if (candidate == block) { live = true; break; }
    }
    if (!live) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_OP,
                        "Insertion block is no longer part of its function");
        return false;
    }
    ctx->insert_block = block;
    ctx->insert_point = block->last;
    return true;
}

anvil_block_t *anvil_get_insert_block(anvil_ctx_t *ctx)
{
    return ctx ? ctx->insert_block : NULL;
}

static bool alloc_should_fail(anvil_ctx_t *ctx)
{
    return ctx && anvil_alloc_fail_next(&ctx->alloc_fail);
}

void *anvil_ctx_malloc(anvil_ctx_t *ctx, size_t size)
{
    if (alloc_should_fail(ctx)) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Injected allocation failure");
        return NULL;
    }
    void *ptr = malloc(size);
    if (!ptr && size != 0) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Out of memory");
    }
    return ptr;
}

void *anvil_ctx_calloc(anvil_ctx_t *ctx, size_t count, size_t size)
{
    if (size != 0 && count > SIZE_MAX / size) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Allocation size overflow");
        return NULL;
    }
    if (alloc_should_fail(ctx)) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Injected allocation failure");
        return NULL;
    }
    void *ptr = calloc(count, size);
    if (!ptr && count != 0 && size != 0) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Out of memory");
    }
    return ptr;
}

void *anvil_ctx_realloc(anvil_ctx_t *ctx, void *ptr, size_t size)
{
    if (alloc_should_fail(ctx)) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Injected allocation failure");
        return NULL;
    }
    void *resized = realloc(ptr, size);
    if (!resized && size != 0) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "Out of memory");
    }
    return resized;
}

anvil_alias_class_t *anvil_alias_class_create(anvil_ctx_t *ctx, anvil_alias_class_t *parent, const char *name)
{
    if (!ctx || (parent && parent->ctx != ctx))
        return NULL;
    anvil_alias_class_t *made = anvil_ctx_calloc(ctx, 1, sizeof(*made));
    char *copy = made ? anvil_ctx_strdup(ctx, name ? name : "") : NULL;
    if (!copy) {
        free(made);
        return NULL;
    }
    made->ctx = ctx;
    made->parent = parent;
    made->root = parent ? parent->root : made;
    made->depth = parent ? parent->depth + 1 : 0;
    made->name = copy;
    made->next = ctx->alias_classes;
    ctx->alias_classes = made;
    return made;
}

const char *anvil_alias_class_name(const anvil_alias_class_t *alias_class)
{
    return alias_class ? alias_class->name : NULL;
}

char *anvil_ctx_strdup(anvil_ctx_t *ctx, const char *str)
{
    if (!str) return NULL;
    size_t len = strlen(str);
    if (len == SIZE_MAX) {
        anvil_set_error(ctx, ANVIL_ERR_NOMEM, "String size overflow");
        return NULL;
    }
    char *copy = anvil_ctx_malloc(ctx, len + 1);
    if (copy) memcpy(copy, str, len + 1);
    return copy;
}

void anvil_test_fail_alloc_after(anvil_ctx_t *ctx, size_t successes)
{
    if (!ctx) return;
    ctx->alloc_fail.enabled = true;
    ctx->alloc_fail.after = successes;
}

void anvil_test_set_aligned_access_bytes(anvil_ctx_t *ctx, uint8_t bytes)
{
    if (!ctx) return;
    ctx->test_aligned_access_bytes = bytes;
    ctx->arch_info_valid = false;
}

void anvil_test_disable_alloc_fail(anvil_ctx_t *ctx)
{
    if (!ctx) return;
    ctx->alloc_fail.enabled = false;
    ctx->alloc_fail.after = 0;
}

/* ============================================================================
 * CPU Model API Implementation
 * ============================================================================ */

anvil_error_t anvil_ctx_set_cpu(anvil_ctx_t *ctx, anvil_cpu_model_t cpu)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;

    /* Validate CPU model exists (via the cpu_table catalogue). */
    const void *info = anvil_cpu_table_find(cpu);
    if (!info && cpu != ANVIL_CPU_GENERIC) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
            "Unknown CPU model: %d", cpu);
        return ANVIL_ERR_INVALID_ARG;
    }
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before setting the CPU model");
        return ANVIL_ERR_NO_TARGET;
    }

    /* Validate CPU model is compatible with current architecture. */
    anvil_arch_t model_arch = anvil_cpu_table_info_arch(info);
    if (info && model_arch != ANVIL_ARCH_COUNT && !anvil_cpu_arch_runs(model_arch, ctx->arch)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
            "CPU model '%s' is not compatible with current architecture",
            anvil_cpu_table_info_name(info));
        return ANVIL_ERR_INVALID_ARG;
    }

    /* The generic model is the platform's baseline, not "no features". */
    if (cpu == ANVIL_CPU_GENERIC)
        cpu = ctx_default_cpu(ctx);

    /* The selected floating-point format must stay usable. */
    const char *problem = anvil_fp_format_problem(ctx, ctx->fp_format, anvil_cpu_model_features(cpu));
    if (problem) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "CPU model '%s': %s", anvil_cpu_table_info_name(anvil_cpu_table_find(cpu)), problem);
        return ANVIL_ERR_INVALID_ARG;
    }
    ctx->cpu_model = cpu;
    anvil_update_cpu_features(ctx);

    return ANVIL_OK;
}

/* The feature a "+name" or "+noname" part of a CPU name names. */
static bool cpu_name_feature(anvil_ctx_t *ctx, const char *part, size_t length, anvil_cpu_features_t *feature, bool *removed)
{
    char name[64];
    if (length >= sizeof name)
        return false;
    memcpy(name, part, length);
    name[length] = '\0';
    *removed = false;
    if (anvil_cpu_feature_lookup(ctx->arch, name, feature))
        return true;
    *removed = strncmp(name, "no", 2) == 0;
    return *removed && anvil_cpu_feature_lookup(ctx->arch, name + 2, feature);
}

/* "model+feature+nofeature...": every part is checked before any applies,
 * then the features apply in order (a later part wins). */
anvil_error_t anvil_ctx_set_cpu_by_name(anvil_ctx_t *ctx, const char *name)
{
    if (!ctx || !name)
        return ANVIL_ERR_INVALID_ARG;
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET, "Select a target before setting the CPU model");
        return ANVIL_ERR_NO_TARGET;
    }
    /* The model is the longest part before a '+' (or the whole name) that
     * names one: some model names hold a '+' ("power5+"). */
    size_t first = strcspn(name, "+");
    size_t length = 0;
    anvil_cpu_model_t cpu = ctx->cpu_model;
    for (size_t end = strlen(name); first && !length && end >= first; end--) {
        char model_name[64];
        if ((name[end] != '\0' && name[end] != '+') || end >= sizeof model_name)
            continue;
        memcpy(model_name, name, end);
        model_name[end] = '\0';
        if (anvil_cpu_model_lookup(ctx->arch, model_name, &cpu))
            length = end;
    }
    if (first && !length) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "Unknown CPU model '%.*s' for %s", (int)first, name, arch_info_table[ctx->arch].name);
        return ANVIL_ERR_INVALID_ARG;
    }
    const char *features = name + length;
    for (const char *part = features; *part == '+'; part += length) {
        part++;
        length = strcspn(part, "+");
        anvil_cpu_features_t feature;
        bool removed;
        if (!cpu_name_feature(ctx, part, length, &feature, &removed)) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "Unknown CPU feature '%.*s' for %s", (int)length, part, arch_info_table[ctx->arch].name);
            return ANVIL_ERR_INVALID_ARG;
        }
        if (removed && (feature & anvil_cpu_mode_features(ctx->arch))) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "CPU feature '%.*s' is the mode of %s or what it needs: it cannot be disabled", (int)length, part,
                            arch_info_table[ctx->arch].name);
            return ANVIL_ERR_INVALID_ARG;
        }
    }
    /* A named model starts from its own set; features alone add to the
     * current overrides. */
    anvil_cpu_features_t old_enabled = ctx->features_enabled;
    anvil_cpu_features_t old_disabled = ctx->features_disabled;
    if (features != name) {
        ctx->features_enabled = 0;
        ctx->features_disabled = 0;
    }
    anvil_error_t error = anvil_ctx_set_cpu(ctx, cpu);
    if (error != ANVIL_OK) {
        ctx->features_enabled = old_enabled;
        ctx->features_disabled = old_disabled;
        anvil_update_cpu_features(ctx);
    }
    for (const char *part = features; error == ANVIL_OK && *part == '+'; part += length) {
        part++;
        length = strcspn(part, "+");
        anvil_cpu_features_t feature;
        bool removed;
        cpu_name_feature(ctx, part, length, &feature, &removed);
        error = removed ? anvil_ctx_disable_feature(ctx, feature) : anvil_ctx_enable_feature(ctx, feature);
    }
    return error;
}

anvil_cpu_model_t anvil_ctx_get_cpu(anvil_ctx_t *ctx)
{
    if (!ctx) return ANVIL_CPU_GENERIC;
    return ctx->cpu_model;
}

void anvil_ctx_set_mir_dump(anvil_ctx_t *ctx, FILE *out)
{
    if (ctx)
        ctx->mir_dump = out;
}

anvil_cpu_features_t anvil_ctx_get_cpu_features(anvil_ctx_t *ctx)
{
    if (!ctx) return 0;
    return ctx->cpu_features;
}

bool anvil_ctx_has_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature)
{
    if (!ctx) return false;
    return (ctx->cpu_features & feature) == feature;
}

anvil_error_t anvil_ctx_enable_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before enabling CPU features");
        return ANVIL_ERR_NO_TARGET;
    }
    /* Feature bits are per architecture family: reject another family's,
     * and one this mode of the family lacks. */
    if (feature & ~anvil_cpu_arch_feature_mask(ctx->arch)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "CPU feature is not defined for the current architecture");
        return ANVIL_ERR_INVALID_ARG;
    }
    
    /* The feature comes with what it needs, and the latest request wins:
     * none of them stays disabled. */
    anvil_cpu_features_t needed = anvil_cpu_features_needed(ctx->arch, feature);
    ctx->features_enabled |= needed;
    ctx->features_disabled &= ~needed;
    anvil_update_cpu_features(ctx);
    
    return ANVIL_OK;
}

anvil_error_t anvil_ctx_disable_feature(anvil_ctx_t *ctx, anvil_cpu_features_t feature)
{
    if (!ctx) return ANVIL_ERR_INVALID_ARG;
    if (!ctx->target_configured) {
        anvil_set_error(ctx, ANVIL_ERR_NO_TARGET,
                        "Select a target before disabling CPU features");
        return ANVIL_ERR_NO_TARGET;
    }
    
    if (feature & anvil_cpu_mode_features(ctx->arch)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG, "CPU feature is the target's mode or what it needs: it cannot be disabled");
        return ANVIL_ERR_INVALID_ARG;
    }
    /* The latest request wins: what needs the feature is no longer enabled. */
    ctx->features_disabled |= feature;
    ctx->features_enabled &= ~anvil_cpu_features_dependent(ctx->arch, feature);
    anvil_update_cpu_features(ctx);
    
    return ANVIL_OK;
}
