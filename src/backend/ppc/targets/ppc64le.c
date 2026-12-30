/*
 * ANVIL - PowerPC 64-bit little-endian backend wrapper.
 *
 * The implementation lives in the shared PowerPC MachineIR backend. This file
 * only exposes the PPC64LE ELFv2 target identity and selects the PPC64LE
 * descriptor.
 */

#include "../ppc_internal.h"

const anvil_ppc_target_desc_t ppc64le_target_desc = {
    .variant = ANVIL_PPC_VARIANT_PPC64LE,
    .arch = ANVIL_ARCH_PPC64LE,
    .name = "ppc64le",
    .word_size = 8,
    .little_endian = true,
    .uses_function_descriptors = false,
    .stack_alignment = 16,
    .min_frame_size = 32,
    .lr_save_offset = 16,
    .toc_save_offset = 24,
    .outgoing_arg_offset = 32,
    .incoming_arg_offset = 32,
    .gpr_arg_regs = ppc_gpr_arg_regs,
    .num_gpr_arg_regs = sizeof(ppc_gpr_arg_regs) / sizeof(ppc_gpr_arg_regs[0]),
    .fpr_arg_regs = ppc64_fpr_arg_regs,
    .num_fpr_arg_regs = sizeof(ppc64_fpr_arg_regs) / sizeof(ppc64_fpr_arg_regs[0]),
    .gpr_return_reg = 3,
    .fpr_return_reg = 1,
    .indirect_call_reg = 12,
    .alloc_gpr_regs = ppc_alloc_gpr_regs,
    .num_alloc_gpr_regs = sizeof(ppc_alloc_gpr_regs) / sizeof(ppc_alloc_gpr_regs[0]),
    .alloc_fpr_regs = ppc_alloc_fpr_regs,
    .num_alloc_fpr_regs = sizeof(ppc_alloc_fpr_regs) / sizeof(ppc_alloc_fpr_regs[0]),
    .scratch_gpr_regs = ppc_scratch_gpr_regs,
    .num_scratch_gpr_regs = sizeof(ppc_scratch_gpr_regs) / sizeof(ppc_scratch_gpr_regs[0]),
    .scratch_fpr_regs = ppc_scratch_fpr_regs,
    .num_scratch_fpr_regs = sizeof(ppc_scratch_fpr_regs) / sizeof(ppc_scratch_fpr_regs[0]),
    .abi_ops = &ppc_elfv2_abi_ops,
    .parenthesized_quoted_operands = true,
};

const anvil_backend_ops_t anvil_backend_ppc64le = {
    .name = "PowerPC 64-bit LE",
    .arch = ANVIL_ARCH_PPC64LE,
    ANVIL_PPC_BACKEND_OPS
};
