/*
 * ANVIL - IBM S/390 backend wrapper.
 *
 * The implementation lives in the SystemZ family MachineIR pipeline.
 * This target emits HLASM for MVS linkage with 31-bit ESA/390 addressing.
 */

#include "../systemz_internal.h"

#define S390_FACTS \
    .arch = ANVIL_ARCH_S390, \
    .ptr_size = 4, \
    .addr_bits = 31, \
    .word_size = 4, \
    .num_fpr = 16, \
    .save_area_size = 72, \
    .stack_alignment = 8, \
    .amode = "31", \
    .rmode = "ANY", \
    .fp_format = ANVIL_FP_HFP, \
    .big_endian = true, \
    .has_64bit_gprs = false, \
    .param_list_reg = 1, \
    .return_addr_reg = 14, \
    .return_gpr = 15, \
    .return_fpr = 0, \
    .base_reg = 12, \
    .save_area_reg = 13, \
    .alloc_fpr_regs = systemz_s390_fprs, \
    .num_alloc_fpr_regs = sizeof(systemz_s390_fprs) / sizeof(systemz_s390_fprs[0]), \
    .scratch_gpr_regs = systemz_scratch_gprs, \
    .num_scratch_gpr_regs = sizeof(systemz_scratch_gprs) / sizeof(systemz_scratch_gprs[0]), \
    .scratch_fpr_regs = systemz_s390_scratch_fprs, \
    .num_scratch_fpr_regs = sizeof(systemz_s390_scratch_fprs) / sizeof(systemz_s390_scratch_fprs[0]), \
    .asm_ops = &systemz_hlasm_ops

const anvil_mainframe_target_desc_t s390_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_S390,
    .name = "IBM S/390",
    S390_FACTS,
    .fp_temp_offset = 72,
    .local_area_offset = 88,
    .alloc_gpr_regs = systemz_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_alloc_gprs) / sizeof(systemz_alloc_gprs[0]),
    .abi_ops = &systemz_mvs_arena_31_abi_ops
};

/* The OS linkage of MVS/ESA, OS/390 and 31-bit z/OS. */
const anvil_mainframe_target_desc_t s390_os_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_S390_OS,
    .name = "IBM S/390 OS LINKAGE",
    S390_FACTS,
    .fp_temp_offset = SYSTEMZ_OS_FP_TEMP_31,
    .local_area_offset = SYSTEMZ_OS_LOCAL_AREA_31,
    .alloc_gpr_regs = systemz_os_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_os_alloc_gprs) / sizeof(systemz_os_alloc_gprs[0]),
    .abi_ops = &systemz_mvs_os_31_abi_ops
};

const anvil_backend_ops_t anvil_backend_s390 = {
    .name = "S/390",
    .arch = ANVIL_ARCH_S390,
    ANVIL_SYSTEMZ_BACKEND_OPS,
    .abi_support = ANVIL_ABI_BIT(ANVIL_ABI_MVS) | ANVIL_ABI_BIT(ANVIL_ABI_MVS_OS),
};
