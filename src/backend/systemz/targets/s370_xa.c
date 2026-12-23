/*
 * ANVIL - IBM S/370-XA backend wrapper.
 *
 * The implementation lives in the SystemZ family MachineIR pipeline.
 * This target emits HLASM for MVS linkage with 31-bit addressing.
 */

#include "../systemz_internal.h"

const anvil_mainframe_target_desc_t s370_xa_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_S370_XA,
    .arch = ANVIL_ARCH_S370_XA,
    .name = "IBM S/370-XA",
    .ptr_size = 4,
    .addr_bits = 31,
    .word_size = 4,
    .num_fpr = 4,
    .save_area_size = 72,
    .fp_temp_offset = 72,
    .stack_alignment = 8,
    .local_area_offset = 88,
    .amode = "31",
    .rmode = "ANY",
    .fp_format = ANVIL_FP_HFP,
    .big_endian = true,
    .has_64bit_gprs = false,
    .param_list_reg = 1,
    .return_addr_reg = 14,
    .return_gpr = 15,
    .return_fpr = 0,
    .base_reg = 12,
    .save_area_reg = 13,
    .alloc_gpr_regs = systemz_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_alloc_gprs) / sizeof(systemz_alloc_gprs[0]),
    .alloc_fpr_regs = systemz_s370_fprs,
    .num_alloc_fpr_regs = sizeof(systemz_s370_fprs) / sizeof(systemz_s370_fprs[0]),
    .scratch_gpr_regs = systemz_scratch_gprs,
    .num_scratch_gpr_regs = sizeof(systemz_scratch_gprs) / sizeof(systemz_scratch_gprs[0]),
    .scratch_fpr_regs = systemz_s370_scratch_fprs,
    .num_scratch_fpr_regs = sizeof(systemz_s370_scratch_fprs) / sizeof(systemz_s370_scratch_fprs[0]),
    .abi_ops = &systemz_mvs_arena_31_abi_ops,
    .asm_ops = &systemz_hlasm_ops
};

const anvil_backend_ops_t anvil_backend_s370_xa = {
    .name = "S/370-XA",
    .arch = ANVIL_ARCH_S370_XA,
    ANVIL_SYSTEMZ_BACKEND_OPS,
    .abi_support = ANVIL_ABI_BIT(ANVIL_ABI_MVS),
};
