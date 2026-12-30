/*
 * ANVIL - IBM z/Architecture backend wrapper.
 *
 * The implementation lives in the SystemZ family MachineIR pipeline.
 * This target binds HLASM to ANVIL's arena linkage (the default ABI),
 * to the OS linkage of z/OS under ANVIL_ABI_MVS_OS (the F4SA chained at
 * the caller's next available byte, a list of 8-byte argument slots: see
 * abi/mvs_os.c), and under ANVIL_ABI_SYSV to the Linux s390x descriptor
 * below.  XPLINK is not supported.
 */

#include "../systemz_internal.h"

#define ZARCH_FACTS \
    .arch = ANVIL_ARCH_ZARCH, \
    .ptr_size = 8, \
    .addr_bits = 64, \
    .word_size = 8, \
    .num_fpr = 16, \
    .save_area_size = 144, \
    .stack_alignment = 8, \
    .amode = "64", \
    .rmode = "ANY", \
    .fp_format = ANVIL_FP_HFP_IEEE, \
    .big_endian = true, \
    .has_64bit_gprs = true, \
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

const anvil_mainframe_target_desc_t zarch_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_ZARCH,
    .name = "IBM Z/ARCHITECTURE",
    ZARCH_FACTS,
    .fp_temp_offset = 144,
    .local_area_offset = 160,
    .alloc_gpr_regs = systemz_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_alloc_gprs) / sizeof(systemz_alloc_gprs[0]),
    .abi_ops = &systemz_mvs_arena_64_abi_ops
};

/* The OS linkage of 64-bit z/OS: F4SA save areas (Metal C's). */
const anvil_mainframe_target_desc_t zarch_os_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_ZARCH_OS,
    .name = "IBM Z/ARCHITECTURE OS LINKAGE",
    ZARCH_FACTS,
    .fp_temp_offset = SYSTEMZ_OS_FP_TEMP_64,
    .local_area_offset = SYSTEMZ_OS_LOCAL_AREA_64,
    .alloc_gpr_regs = systemz_os_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(systemz_os_alloc_gprs) / sizeof(systemz_os_alloc_gprs[0]),
    .abi_ops = &systemz_mvs_os_64_abi_ops
};

/* The Linux s390x ELF ABI (the zSeries ELF ABI supplement): arguments in
 * R2-R6 and F0/F2/F4/F6, results in R2 and F0, R15 the stack pointer with
 * the 160-byte register save area at its bottom, R6-R15 and F8-F15
 * preserved by the callee; IEEE floating point.  R0, R1, R14 and F0 are the
 * printer's temporaries as under MVS; R12 bases the literal pool; R11 and
 * R13 join the allocation pool (R11 bases instead a frame that dynamic
 * allocation moves the stack pointer under). */
static const int elf_alloc_gprs[] = {2, 3, 4, 5, 6, 7, 8, 9, 10, 13, SYSTEMZ_ELF_FRAME_POINTER};

const anvil_mainframe_target_desc_t zarch_linux_target_desc = {
    .variant = ANVIL_MAINFRAME_VARIANT_ZARCH_LINUX,
    .arch = ANVIL_ARCH_ZARCH,
    .name = "IBM Z/ARCHITECTURE LINUX",
    .ptr_size = 8,
    .addr_bits = 64,
    .word_size = 8,
    .num_fpr = 16,
    .save_area_size = SYSTEMZ_ELF_SAVE_AREA,
    .local_area_offset = SYSTEMZ_ELF_SAVE_AREA,
    .stack_alignment = 8,
    .amode = "64",
    .fp_format = ANVIL_FP_IEEE754,
    .big_endian = true,
    .has_64bit_gprs = true,
    .param_list_reg = -1,
    .return_addr_reg = SYSTEMZ_ELF_RETURN_ADDRESS,
    .return_gpr = 2,
    .return_fpr = 0,
    .base_reg = SYSTEMZ_ELF_LITERAL_BASE,
    .save_area_reg = SYSTEMZ_ELF_STACK_POINTER,
    .alloc_gpr_regs = elf_alloc_gprs,
    .num_alloc_gpr_regs = sizeof(elf_alloc_gprs) / sizeof(elf_alloc_gprs[0]),
    .alloc_fpr_regs = systemz_s390_fprs,
    .num_alloc_fpr_regs = sizeof(systemz_s390_fprs) / sizeof(systemz_s390_fprs[0]),
    .scratch_gpr_regs = systemz_scratch_gprs,
    .num_scratch_gpr_regs = sizeof(systemz_scratch_gprs) / sizeof(systemz_scratch_gprs[0]),
    .scratch_fpr_regs = systemz_s390_scratch_fprs,
    .num_scratch_fpr_regs = sizeof(systemz_s390_scratch_fprs) / sizeof(systemz_s390_scratch_fprs[0]),
    .abi_ops = &systemz_elf64_abi_ops,
    .asm_ops = &systemz_gas_ops
};

const anvil_backend_ops_t anvil_backend_zarch = {
    .name = "z/Architecture",
    .arch = ANVIL_ARCH_ZARCH,
    ANVIL_SYSTEMZ_BACKEND_OPS,
    .abi_support = ANVIL_ABI_BIT(ANVIL_ABI_MVS) | ANVIL_ABI_BIT(ANVIL_ABI_MVS_OS) | ANVIL_ABI_BIT(ANVIL_ABI_SYSV),
};
