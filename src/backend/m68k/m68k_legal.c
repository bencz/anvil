/* MachineIR legality for the m68k family and its allocation setup. */

#include "m68k_internal.h"
#include "../common/mir_isel.h"
#include "../common/mir_legal.h"

static bool m68k_result_ok(const anvil_mir_legal_target_t *target, const anvil_mir_vreg_info_t *info)
{
    (void)target;
    if (info->reg_class == ANVIL_MIR_REG_FPR)
        return info->fixed_phys_reg == 0;
    return info->reg_class == ANVIL_MIR_REG_GPR && (info->fixed_phys_reg == M68K_D0 || info->fixed_phys_reg == M68K_A0);
}

/* The only register argument: the hidden result pointer in a1. */
static bool m68k_arg_ok(const anvil_mir_legal_target_t *target, const anvil_mir_vreg_info_t *info)
{
    (void)target;
    return info->reg_class == ANVIL_MIR_REG_GPR && info->size_bits == 32 && info->fixed_phys_reg == M68K_A1;
}

static bool m68k_legal_hook(const anvil_mir_legal_target_t *target, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *instr, char *error,
                            size_t error_len, bool *decided)
{
    static const anvil_mir_legal_call_t call_rules = {
        .fixed_result = true, .result_ok = m68k_result_ok, .target_reg = -1, .fixed_args = true, .arg_ok = m68k_arg_ok};
    *decided = true;
    switch (instr->op) {
    case ANVIL_MIR_OP_CALL:
        return anvil_mir_legal_call(target, &call_rules, mir, index, instr, error, error_len);
    case ANVIL_MIR_OP_VA_START: {
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, instr->def);
        if (instr->has_imm && instr->imm >= 0 && instr->imm % M68K_WORD_BYTES == 0 && def && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits == 32)
            return true;
        return anvil_format_failure(error, error_len, "m68k MIR va_start %zu needs a pointer result and a word-aligned argument offset", index);
    }
    case ANVIL_MIR_OP_CALL_RESULT: {
        /* The second result word, in d1. */
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, instr->def);
        if (def && def->reg_class == ANVIL_MIR_REG_GPR && def->size_bits == 32 && def->has_fixed_reg && def->fixed_phys_reg == M68K_D1)
            return true;
        return anvil_format_failure(error, error_len, "m68k MIR call result %zu must be a word fixed to d1", index);
    }
    case ANVIL_MIR_OP_RET_VALUE_PART:
        return true;
    case ANVIL_MIR_OP_ATOMIC: {
        /* cas performs the read-modify-writes (68020 to 68060). */
        bool exchanges = instr->ir_op == ANVIL_OP_ATOMIC_RMW || instr->ir_op == ANVIL_OP_ATOMIC_CMPXCHG;
        if (exchanges && !(anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_M68K_CAS))
            return anvil_format_failure(error, error_len, "m68k MIR atomic %zu needs cas, which the CPU model lacks", index);
        *decided = false;
        return true;
    }
    case ANVIL_MIR_OP_VECTOR:
        return anvil_format_failure(error, error_len, "m68k MIR instruction %zu has no m68k form", index);
    default:
        *decided = false;
        return true;
    }
}

bool anvil_m68k_verify_mir_legal(const anvil_mir_func_t *mir, char *error, size_t error_len)
{
    anvil_mir_legal_target_t target = {
        .name = "m68k",
        .widths = {[ANVIL_MIR_REG_GPR] = ANVIL_MIR_WIDTH(8) | ANVIL_MIR_WIDTH(16) | ANVIL_MIR_WIDTH(32),
                   [ANVIL_MIR_REG_FPR] = ANVIL_MIR_WIDTH(32) | ANVIL_MIR_WIDTH(64)},
        .num_regs = {[ANVIL_MIR_REG_GPR] = M68K_NUM_GPR, [ANVIL_MIR_REG_FPR] = M68K_NUM_FPR},
        .pointer_bits = 32,
        /* Narrow arguments sit at the end of their word. */
        .stack_arg_align = 1,
        .scalar_isa = m68k_scalar_isa,
        .scalar_isa_count = m68k_scalar_isa_count,
        .hook = m68k_legal_hook,
    };
    return anvil_mir_verify_legal(&target, mir, error, error_len);
}

static bool m68k_allocation_verify(const anvil_mir_func_t *mir, const void *user)
{
    (void)user;
    return anvil_m68k_verify_mir_legal(mir, NULL, 0);
}

/* Calls change what the convention lets them change. */
static bool m68k_allocation_clobbers(anvil_mir_func_t *mir, const void *user)
{
    const anvil_m68k_abi_t *abi = user;
    for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, index, &info))
            return false;
        if (info.op != ANVIL_MIR_OP_CALL)
            continue;
        if (!anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_GPR, info.clobbers[ANVIL_MIR_REG_GPR] | abi->call_gpr_clobbers) ||
            !anvil_mir_set_instr_clobbers(mir, index, ANVIL_MIR_REG_FPR, info.clobbers[ANVIL_MIR_REG_FPR] | abi->call_fpr_clobbers))
            return false;
    }
    return true;
}

static bool m68k_allocation_printer(anvil_mir_func_t *mir, const void *user)
{
    (void)user;
    return anvil_m68k_annotate_printer(mir);
}

static bool m68k_allocation_registerless(anvil_mir_func_t *mir, const void *user)
{
    (void)user;
    return anvil_m68k_mark_registerless(mir);
}

bool anvil_m68k_regalloc_mir(anvil_mir_func_t *mir)
{
    const anvil_m68k_abi_t *abi = &anvil_m68k_sysv_abi;
    if (!mir)
        return false;
    /* The pool less a realigned frame's base. */
    int gprs[M68K_NUM_GPR];
    int num_gprs = 0;
    int base = anvil_mir_frame_realignment(mir, M68K_WORD_BYTES) ? abi->realign_base_reg : -1;
    for (size_t i = 0; i < abi->num_alloc_gpr && num_gprs < M68K_NUM_GPR; i++)
        if (abi->alloc_gpr[i] != base)
            gprs[num_gprs++] = abi->alloc_gpr[i];
    /* Bytes, words and the results of the data-only operations live in the
     * data registers (anvil_m68k_annotate_printer marks the latter). */
    anvil_regalloc_class_config_t configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = num_gprs, .phys_regs = gprs, .two_address = true, .narrow_bits = 16,
         .narrow_regs = M68K_DATA_REGS, .base_regs = M68K_ADDRESS_REGS},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = (int)abi->num_alloc_fpr, .phys_regs = abi->alloc_fpr, .two_address = true},
    };
    /* The printer writes a register only where the instruction declares it
     * (its result, clobbers or printer scratch); a0 is its own. */
    anvil_regalloc_class_config_t scratch_configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = (int)abi->num_scratch_gpr, .phys_regs = abi->scratch_gpr, .narrow_bits = 16,
         .narrow_regs = M68K_DATA_REGS, .printer_declares_writes = true},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = (int)abi->num_scratch_fpr, .phys_regs = abi->scratch_fpr, .printer_declares_writes = true},
    };
    anvil_mir_allocation_t allocation = {
        .verify = m68k_allocation_verify,
        .annotate_clobbers = m68k_allocation_clobbers,
        .address_mode = anvil_m68k_address_mode,
        .annotate_printer = m68k_allocation_printer,
        .mark_registerless = m68k_allocation_registerless,
        .configs = configs,
        .num_configs = sizeof(configs) / sizeof(configs[0]),
        .scratch_configs = scratch_configs,
        .num_scratch_configs = sizeof(scratch_configs) / sizeof(scratch_configs[0]),
        /* Frame-relative, the caller's area: readable anywhere. */
        .incoming_args_reloadable = true,
        .keeps_flags = m68k_keeps_flags,
        .tests_result = m68k_tests_result,
        .unsaved_registers = {[ANVIL_MIR_REG_GPR] = abi->call_gpr_clobbers, [ANVIL_MIR_REG_FPR] = abi->call_fpr_clobbers},
        .schedule_folds = ANVIL_MIR_GLUE_LOAD_OPERAND,
        .user = abi,
        .mir_user = mir,
    };
    return anvil_mir_allocate(mir, &allocation);
}
