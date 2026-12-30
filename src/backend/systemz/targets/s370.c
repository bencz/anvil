/*
 * ANVIL - IBM S/370 backend wrapper.
 *
 * The implementation lives in the SystemZ family MachineIR pipeline.
 * This target emits Assembler XF's subset of HLASM (MVS 3.8's and VM/370's
 * assembler, which names no addressing modes) with 24-bit addressing.
 */

#include "../systemz_internal.h"

#define S370_FACTS \
    .arch = ANVIL_ARCH_S370, \
    .ptr_size = 4, \
    .addr_bits = 24, \
    .word_size = 4, \
    .num_fpr = 4, \
    .save_area_size = 72, \
    .stack_alignment = 8, \
    .fp_format = ANVIL_FP_HFP, \
    .big_endian = true, \
    .has_64bit_gprs = false, \
    .param_list_reg = 1, \
    .return_addr_reg = 14, \
    .return_gpr = 15, \
    .return_fpr = 0, \
    .base_reg = 12, \
    .save_area_reg = 13, \
    .alloc_fpr_regs = systemz_s370_fprs, \
    .num_alloc_fpr_regs = sizeof(systemz_s370_fprs) / sizeof(systemz_s370_fprs[0]), \
    .scratch_gpr_regs = systemz_scratch_gprs, \
    .num_scratch_gpr_regs = sizeof(systemz_scratch_gprs) / sizeof(systemz_scratch_gprs[0]), \
    .scratch_fpr_regs = systemz_s370_scratch_fprs, \
    .num_scratch_fpr_regs = sizeof(systemz_s370_scratch_fprs) / sizeof(systemz_s370_scratch_fprs[0]), \
    .asm_ops = &systemz_xf_ops

const anvil_mainframe_target_desc_t s370_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_S370,
    .name = "IBM S/370",
    S370_FACTS,
    .fp_temp_offset = 72,
    .local_area_offset = 88,
    .alloc_gpr_regs = systemz_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_alloc_gprs) / sizeof(systemz_alloc_gprs[0]),
    .abi_ops = &systemz_mvs_arena_31_abi_ops
};

/* The OS linkage of MVS 3.8 (GCCMVS and PDPCLIB), in Assembler XF. */
const anvil_mainframe_target_desc_t s370_os_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_S370_OS,
    .name = "IBM S/370 OS LINKAGE",
    S370_FACTS,
    .fp_temp_offset = SYSTEMZ_OS_FP_TEMP_31,
    .local_area_offset = SYSTEMZ_OS_LOCAL_AREA_31,
    .alloc_gpr_regs = systemz_os_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_os_alloc_gprs) / sizeof(systemz_os_alloc_gprs[0]),
    .abi_ops = &systemz_mvs_os_31_abi_ops
};

const anvil_backend_ops_t anvil_backend_s370 = {
    .name = "S/370",
    .arch = ANVIL_ARCH_S370,
    ANVIL_SYSTEMZ_BACKEND_OPS,
    .abi_support = ANVIL_ABI_BIT(ANVIL_ABI_MVS) | ANVIL_ABI_BIT(ANVIL_ABI_MVS_OS),
};
