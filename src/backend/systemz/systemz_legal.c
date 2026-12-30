#include "systemz_internal.h"
#include "../common/ir_lower.h"
#include "../common/mir_legal.h"

bool systemz_is_call_preparation(const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *instr)
{
    return instr->op == ANVIL_MIR_OP_SPILL_LOAD || anvil_mir_instr_recomputable(mir, index);
}

static bool systemz_verify_call_bundles(const anvil_mir_func_t *mir, char *error, size_t error_len)
{
    size_t num_instrs = anvil_mir_num_instrs(mir);
    for (size_t i = 0; i < num_instrs; i++) {
        anvil_mir_instr_info_t instr;
        if (!anvil_mir_get_instr_info(mir, i, &instr)) {
            return anvil_format_failure(error, error_len, "cannot inspect instruction %zu", i);
        }
        if (instr.op != ANVIL_MIR_OP_CALL_STACK_ARG)
            continue;

        size_t expected = 0;
        anvil_mir_block_t block = instr.block;
        for (;;) {
            if (!instr.has_imm || instr.imm != (int64_t)expected || instr.num_uses != 1 || instr.block != block) {
                return anvil_format_failure(error, error_len, "malformed call argument bundle at instruction %zu", i);
            }
            expected++;
            i++;
            /* Reloads and rematerialized constants may prepare the next
               argument inside the logical call bundle. */
            while (i < num_instrs && anvil_mir_get_instr_info(mir, i, &instr) && instr.block == block && systemz_is_call_preparation(mir, i, &instr)) {
                i++;
            }
            if (i >= num_instrs || !anvil_mir_get_instr_info(mir, i, &instr)) {
                return anvil_format_failure(error, error_len, "unterminated call argument bundle");
            }
            if (instr.op != ANVIL_MIR_OP_CALL_STACK_ARG || instr.block != block) {
                break;
            }
        }

        if (instr.op != ANVIL_MIR_OP_CALL || instr.block != block) {
            return anvil_format_failure(error, error_len, "call argument bundle is not followed by its call");
        }
    }
    return true;
}

static bool systemz_legal_hook(const anvil_mir_legal_target_t *target, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *instr,
                               char *error, size_t error_len, bool *decided)
{
    const anvil_mainframe_target_desc_t *desc = target->user;
    *decided = true;
    /* Vectors travel through no call, return or scalar instruction. */
    if (!anvil_vector_mir_operands_legal(mir, index, instr, target->widths[ANVIL_MIR_REG_VECTOR]))
        return anvil_format_failure(error, error_len, "%s MIR instruction %zu has no legal vector form", desc->name, index);
    switch (instr->op) {
    case ANVIL_MIR_OP_CALL:
        return instr->call_cc == desc->abi_ops->cc || anvil_format_failure(error, error_len, "%s call uses an unsupported calling convention", desc->name);
    case ANVIL_MIR_OP_VA_START:
        /* An MVS variadic function reads its parameter list instead. */
        return desc->abi_ops->emit_va_start || anvil_format_failure(error, error_len, "%s MIR instruction %zu uses unsupported opcode", desc->name, index);
    case ANVIL_MIR_OP_CALL_RESULT: {
        /* The low word of a pair result (see systemz_abi_ops_t). */
        const anvil_mir_vreg_info_t *def = anvil_mir_get_vreg_info(mir, instr->def);
        anvil_mir_instr_info_t call;
        if (desc->abi_ops->pair_low_gpr < 0 || !def || def->reg_class != ANVIL_MIR_REG_GPR || def->size_bits != 32 || index == 0 ||
            !anvil_mir_get_instr_info(mir, index - 1, &call) || call.op != ANVIL_MIR_OP_CALL || call.def == ANVIL_MIR_NO_VREG)
            return anvil_format_failure(error, error_len, "%s call result %zu must be the low word of a pair result", desc->name, index);
        return true;
    }
    case ANVIL_MIR_OP_RET_VALUE_PART:
        return desc->abi_ops->pair_low_gpr >= 0 || anvil_format_failure(error, error_len, "%s cannot return a word pair", desc->name);
    case ANVIL_MIR_OP_DECIMAL: {
        /* The shapes the decimal instructions take (systemz_lower_decimal chose them). */
        anvil_decimal_operand_t operands[DECIMAL_MIR_OPERANDS];
        for (unsigned i = 0; i < DECIMAL_MIR_OPERANDS; i++)
            operands[i] = anvil_decimal_mir_operand(instr->imm, i);
        return systemz_decimal_inline(anvil_decimal_mir_routine(instr->imm), operands, desc->has_64bit_gprs) ||
               anvil_format_failure(error, error_len, "%s decimal instruction %zu has a shape the decimal instructions do not take", desc->name, index);
    }
    case ANVIL_MIR_OP_LOAD:
    case ANVIL_MIR_OP_STORE: {
        *decided = false;
        anvil_mir_vreg_t value = instr->op == ANVIL_MIR_OP_LOAD ? instr->def : anvil_mir_get_instr_use(mir, index, 0);
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, value);
        size_t access_bytes = info ? (size_t)anvil_mir_size_bytes(info->size_bits) : 0;
        if (instr->has_imm && !systemz_access_displacement_fits(instr->imm, access_bytes, anvil_mir_func_cpu_features(mir)))
            return anvil_format_failure(error, error_len, "%s memory displacement %lld is out of range", desc->name, (long long)instr->imm);
        if (instr->memory_update != ANVIL_MIR_OP_INVALID) {
            /* A storage-and-immediate form for the operation, the width and
             * the address (the constant's range is the printer's check). */
            const anvil_mir_vreg_info_t *value = anvil_mir_get_vreg_info(mir, anvil_mir_get_instr_use(mir, index, 0));
            int64_t operand;
            if (!value || instr->index_scale ||
                !systemz_storage_update(instr->memory_update, value->size_bits, 0, instr->has_imm ? instr->imm : 0, anvil_mir_func_cpu_features(mir), &operand))
                return anvil_format_failure(error, error_len, "%s MIR store %zu updates storage in a form the CPU lacks", desc->name, index);
        }
        return true;
    }
    default:
        *decided = false;
        return true;
    }
}

bool anvil_mainframe_verify_mir_legal(const anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, char *error, size_t error_len)
{
    const anvil_mainframe_target_desc_t *desc = anvil_mainframe_get_target_desc(variant);
    if (!desc || !mir)
        return anvil_format_failure(error, error_len, "invalid mainframe MIR input");
    uint8_t gpr_widths = ANVIL_MIR_WIDTH(8) | ANVIL_MIR_WIDTH(16) | ANVIL_MIR_WIDTH(32) | (desc->has_64bit_gprs ? ANVIL_MIR_WIDTH(64) : 0);
    anvil_mir_legal_target_t target = {
        .name = desc->name,
        .widths = {[ANVIL_MIR_REG_GPR] = gpr_widths, [ANVIL_MIR_REG_FPR] = ANVIL_MIR_WIDTH(32) | ANVIL_MIR_WIDTH(64),
                   [ANVIL_MIR_REG_VECTOR] = ANVIL_MIR_WIDTH(SYSTEMZ_VECTOR_BYTES * 8)},
        .num_regs = {[ANVIL_MIR_REG_GPR] = 16, [ANVIL_MIR_REG_FPR] = 16, [ANVIL_MIR_REG_VECTOR] = SYSTEMZ_VECTOR_REGS},
        .pointer_bits = (uint16_t)(desc->ptr_size * 8),
        /* Stack-argument immediates number the parameter-list entries, or
         * are byte offsets aligned to the value's size. */
        .stack_arg_align = desc->abi_ops->parameter_list ? 1 : 0,
        .select_classes = ANVIL_IR_SELECT_EVERY_CLASS,
        .hook = systemz_legal_hook,
        .user = desc,
    };
    target.scalar_isa = systemz_isa_table(&target.scalar_isa_count);
    target.vector_isa = systemz_isa_table(&target.vector_isa_count);
    /* Arguments travel in the parameter list (the call bundle). */
    return anvil_mir_verify_legal(&target, mir, error, error_len) && (!desc->abi_ops->parameter_list || systemz_verify_call_bundles(mir, error, error_len));
}

bool anvil_systemz_indexed_displacement(anvil_backend_t *be, int64_t displacement, size_t access_bytes)
{
    return be && be->ctx && systemz_access_displacement_fits(displacement, access_bytes, anvil_ctx_get_cpu_features(be->ctx));
}

bool anvil_systemz_select_spreads_constant_adds(anvil_backend_t *be)
{
    return be && be->ctx && (anvil_ctx_get_cpu_features(be->ctx) & ANVIL_FEATURE_ZARCH_DISTINCT);
}

bool anvil_systemz_select_branchless(anvil_backend_t *be, const anvil_select_query_t *query)
{
    return query->kind == ANVIL_SELECT_INTEGER && systemz_loads_on_condition(anvil_ctx_get_cpu_features(be->ctx));
}

/* D(X,B): base + index + a displacement (systemz_access_displacement_fits
 * for the CPU features of the function `user` is). */
static bool systemz_address_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    return extend == ANVIL_MIR_INDEX_PLAIN && scale <= 1 &&
           systemz_access_displacement_fits(disp, (size_t)anvil_mir_size_bytes(access_bits), anvil_mir_func_cpu_features(user));
}

/* The storage-and-immediate updates (systemz_storage_update) for the CPU
 * features of the function `user` is: a constant, no index. */
static bool systemz_memory_update(void *user, const anvil_mir_memory_update_t *update)
{
    int64_t operand;
    return update->constant && !update->indexed &&
           systemz_storage_update(update->op, update->bits, update->value, update->displacement, anvil_mir_func_cpu_features(user), &operand);
}

/* LHI takes a signed 16-bit value; anything else (floating constants
 * included) is a literal-pool load. */
static bool systemz_expensive_constant(void *user, anvil_mir_reg_class_t reg_class, uint16_t size_bits, int64_t value)
{
    (void)user;
    (void)size_bits;
    return reg_class != ANVIL_MIR_REG_GPR || !systemz_simm16(value);
}

bool anvil_mainframe_regalloc_mir(anvil_mir_func_t *mir, anvil_mainframe_variant_t variant)
{
    const anvil_mainframe_target_desc_t *desc = anvil_mainframe_get_target_desc(variant);
    if (!desc)
        return false;
    return anvil_mainframe_regalloc_mir_features(mir, variant, anvil_cpu_model_features(anvil_arch_default_cpu(desc->arch)));
}

typedef struct {
    const anvil_mainframe_target_desc_t *desc;
    anvil_mainframe_variant_t variant;
    anvil_cpu_features_t features;
} systemz_allocation_t;

/* The constant `vreg` holds: one MOV of an immediate defines it and
 * nothing else does. */
static bool systemz_constant_value(const anvil_mir_func_t *mir, anvil_mir_vreg_t vreg, int64_t *value)
{
    size_t definitions = 0;
    anvil_mir_instr_info_t info;
    for (size_t index = 0; index < anvil_mir_num_instrs(mir) && definitions < 2; index++) {
        if (!anvil_mir_get_instr_info(mir, index, &info) || info.def != vreg)
            continue;
        definitions++;
        if (info.op != ANVIL_MIR_OP_MOV || !info.has_imm || info.num_uses || info.symbol)
            return false;
        *value = info.imm;
    }
    return definitions == 1;
}

/* anvil_mir_tests_result_fn: and, or and xor set the condition code from
 * their result, and so do the adds and subtracts that systemz_add_constant
 * prints with code 0 for zero: of a nonzero 32-bit constant, where the
 * linkage masks the fixed-point overflow (AHI, AHIK, AFI and their G forms;
 * a word's -2^31 aside).  Not a register add (ALR, ALGR: code 0 is no zero
 * there), not the MVS linkage's logical forms, and not a 64-bit add before
 * the distinct-operands facility, which into another register is LA or LAY
 * and sets no code. */
static bool systemz_allocation_tests_result(const void *user, const anvil_mir_func_t *mir, size_t index, const anvil_mir_instr_info_t *info)
{
    const systemz_allocation_t *target = user;
    if (info->op == ANVIL_MIR_OP_AND || info->op == ANVIL_MIR_OP_OR || info->op == ANVIL_MIR_OP_XOR)
        return true;
    if ((info->op != ANVIL_MIR_OP_ADD && info->op != ANVIL_MIR_OP_SUB) || info->num_uses != 2 || !target->desc->abi_ops->overflow_masked)
        return false;
    const anvil_mir_vreg_info_t *def = info->def == ANVIL_MIR_NO_VREG ? NULL : anvil_mir_get_vreg_info(mir, info->def);
    int64_t constant;
    if (!def || def->reg_class != ANVIL_MIR_REG_GPR || !systemz_constant_value(mir, anvil_mir_get_instr_use(mir, index, 1), &constant))
        return false;
    bool wide = def->size_bits > 32;
    if (wide && !(target->features & ANVIL_FEATURE_ZARCH_DISTINCT))
        return false;
    int64_t addend = info->op == ANVIL_MIR_OP_SUB ? (int64_t)(0 - (uint64_t)constant) : constant;
    if (!wide)
        addend = (int32_t)(uint32_t)addend;
    return addend != 0 && addend >= INT32_MIN && addend <= INT32_MAX && (wide || addend != INT32_MIN);
}

static bool systemz_allocation_verify(const anvil_mir_func_t *mir, const void *user)
{
    const systemz_allocation_t *target = user;
    return anvil_mainframe_verify_mir_legal(mir, target->variant, NULL, 0);
}

static bool systemz_allocation_registerless(anvil_mir_func_t *mir, const void *user)
{
    const systemz_allocation_t *target = user;
    return anvil_systemz_mark_registerless(mir, target->desc, target->features);
}

static bool systemz_has_vectors(const anvil_mir_func_t *mir)
{
    size_t count = anvil_mir_num_vregs(mir);
    for (size_t vreg = 0; vreg < count; vreg++) {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, (anvil_mir_vreg_t)vreg);
        if (info && info->reg_class == ANVIL_MIR_REG_VECTOR)
            return true;
    }
    return false;
}

/* The vector instructions the printer works through a second temporary
 * (systemz_vector_needs_scratch) declare it their scratch. */
static bool systemz_declare_vector_scratch(anvil_mir_func_t *mir, anvil_cpu_features_t features)
{
    size_t count;
    const anvil_vector_isa_t *table = systemz_isa_table(&count);
    for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, index, &info))
            return false;
        const anvil_vector_isa_t *isa = info.op == ANVIL_MIR_OP_VECTOR ? anvil_vector_isa_for_mir(table, count, mir, index, &info, features) : NULL;
        if (systemz_vector_needs_scratch(isa, &info) &&
            !anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_VECTOR, info.scratch[ANVIL_MIR_REG_VECTOR] | UINT64_C(1) << SYSTEMZ_VECTOR_SCRATCH))
            return false;
    }
    return true;
}

/* The atomic operations on a byte or halfword work through pool
 * registers besides the printer's temporaries (systemz_atomic_scratch). */
static bool systemz_declare_atomic_scratch(anvil_mir_func_t *mir)
{
    for (size_t index = 0; index < anvil_mir_num_instrs(mir); index++) {
        anvil_mir_instr_info_t info;
        if (!anvil_mir_get_instr_info(mir, index, &info))
            return false;
        uint64_t scratch = systemz_atomic_scratch(mir, index, &info);
        if (scratch && !anvil_mir_set_instr_scratch(mir, index, ANVIL_MIR_REG_GPR, info.scratch[ANVIL_MIR_REG_GPR] | scratch))
            return false;
    }
    return true;
}

bool anvil_mainframe_regalloc_mir_features(anvil_mir_func_t *mir, anvil_mainframe_variant_t variant, anvil_cpu_features_t features)
{
    const anvil_mainframe_target_desc_t *desc = anvil_mainframe_get_target_desc(variant);
    if (!desc)
        return false;
    systemz_allocation_t target = {desc, variant, features};

    /* The FP register file depends on the CPU model (see systemz_target.c). */
    bool afp = (features & ANVIL_FEATURE_ZARCH_BFP) != 0;
    const int *fprs = afp ? systemz_s390_fprs : systemz_s370_fprs;
    int num_fprs = afp ? (int)(sizeof(systemz_s390_fprs) / sizeof(int)) : (int)(sizeof(systemz_s370_fprs) / sizeof(int));
    const int *scratch_fprs = afp ? systemz_s390_scratch_fprs : systemz_s370_scratch_fprs;
    int num_scratch_fprs = afp ? (int)(sizeof(systemz_s390_scratch_fprs) / sizeof(int)) : (int)(sizeof(systemz_s370_scratch_fprs) / sizeof(int));
    /* The pool less the frame's base under a dynamic allocation and the
     * entry's stack pointer in a realigned frame. */
    int gprs[SYSTEMZ_LAST_REG + 1];
    int num_gprs = 0;
    int dynamic = anvil_mir_moves_stack_pointer(mir) ? desc->abi_ops->dynamic_frame_reg : -1;
    int entry = desc->abi_ops->realigns_frame && anvil_mir_frame_realignment(mir, 1) ? desc->abi_ops->realign_entry_reg : -1;
    for (size_t i = 0; i < desc->num_alloc_gpr_regs && num_gprs < SYSTEMZ_LAST_REG + 1; i++) {
        if (desc->alloc_gpr_regs[i] != dynamic && desc->alloc_gpr_regs[i] != entry)
            gprs[num_gprs++] = desc->alloc_gpr_regs[i];
    }
    /* Arithmetic overwrites its first operand (AR/AGR/AHI, ADBR...); the
     * vector forms name a result of their own.  A call keeps a vector
     * register only in the FPR it holds (call_vector_partial).  The vector
     * class exists in a function with vectors only: its aliases keep a
     * reload from the FPRs they share. */
    const systemz_abi_ops_t *abi = desc->abi_ops;
    anvil_regalloc_class_config_t configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = num_gprs, .phys_regs = gprs, .two_address = true},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = num_fprs, .phys_regs = fprs, .two_address = true},
        {.reg_class = ANVIL_MIR_REG_VECTOR, .num_phys_regs = SYSTEMZ_NUM_ALLOC_VECTOR_REGS, .phys_regs = systemz_vector_regs,
         .partially_preserved = abi->call_vector_partial, .preserved_bits = SYSTEMZ_FPR_BITS, .aliases = systemz_vector_fprs,
         .num_aliases = SYSTEMZ_NUM_VECTOR_FPRS}};
    /* hlasm.c's temporaries (R0, R1, R14, R15, F0, V0) are outside the
     * pools: it writes pool registers only as results, across calls or as
     * an instruction's declared scratch (V29, systemz_declare_vector_scratch;
     * an atomic field's mask and operands, systemz_declare_atomic_scratch). */
    anvil_regalloc_class_config_t scratch_configs[] = {
        {.reg_class = ANVIL_MIR_REG_GPR, .num_phys_regs = (int)desc->num_scratch_gpr_regs, .phys_regs = desc->scratch_gpr_regs,
         .printer_declares_writes = true},
        {.reg_class = ANVIL_MIR_REG_FPR, .num_phys_regs = num_scratch_fprs, .phys_regs = scratch_fprs, .printer_declares_writes = true},
        {.reg_class = ANVIL_MIR_REG_VECTOR, .num_phys_regs = SYSTEMZ_NUM_SCRATCH_VECTOR_REGS, .phys_regs = systemz_scratch_vector_regs,
         .printer_declares_writes = true}};
    bool vectors = systemz_has_vectors(mir);
    if ((vectors && !systemz_declare_vector_scratch(mir, features)) || !systemz_declare_atomic_scratch(mir))
        return false;
    size_t num_classes = sizeof(configs) / sizeof(configs[0]) - (vectors ? 0 : 1);
    anvil_mir_allocation_t allocation = {
        .verify = systemz_allocation_verify,
        .address_mode = systemz_address_mode,
        .expensive_constant = systemz_expensive_constant,
        .memory_update = systemz_memory_update,
        .mir_user = mir,
        .mark_registerless = systemz_allocation_registerless,
        .configs = configs,
        .num_configs = num_classes,
        .scratch_configs = scratch_configs,
        .num_scratch_configs = num_classes,
        .incoming_args_reloadable = desc->abi_ops->incoming_args_reloadable,
        /* LA, or LAY with long displacements (systemz_emit_frame_address). */
        .frame_reach = (anvil_mir_func_cpu_features(mir) & ANVIL_FEATURE_ZARCH_LONGDISP) ? SYSTEMZ_LONG_DISP_MAX : SYSTEMZ_SHORT_DISP_MAX,
        .keeps_flags = systemz_keeps_flags,
        .tests_result = systemz_allocation_tests_result,
        /* What a call may change, and every general register where the
         * prologue saves them all (STM R14,R12 under MVS). */
        .unsaved_registers = {[ANVIL_MIR_REG_GPR] = desc->abi_ops->saves_every_gpr ? UINT64_MAX : desc->abi_ops->call_gpr_clobbers,
                              [ANVIL_MIR_REG_FPR] = desc->abi_ops->call_fpr_clobbers,
                              [ANVIL_MIR_REG_VECTOR] = desc->abi_ops->call_vector_clobbers},
        .schedule_folds = ANVIL_MIR_GLUE_LOAD_OPERAND | ANVIL_MIR_GLUE_SHIFTED_OPERAND | ANVIL_MIR_GLUE_ROTATE_MASK,
        .user = &target,
    };
    return anvil_mir_allocate(mir, &allocation);
}
