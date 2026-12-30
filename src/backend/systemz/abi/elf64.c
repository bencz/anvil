/* The Linux s390x ELF ABI (the zSeries ELF ABI supplement), printed in the
 * GNU assembler's syntax (asm/gas.c).
 *
 * Arguments: integers and pointers in R2-R6, extended to 64 bits by the
 * caller; float and double in F0, F2, F4, F6; the rest in doublewords from
 * 160 bytes above the caller's stack pointer, a narrower value at the end
 * of its doubleword.  An aggregate of 1, 2, 4 or 8 bytes travels as an
 * integer of its size (one float or double alone: as that floating value);
 * any other is passed by reference to a copy the caller makes.  Results:
 * R2 (extended to 64 bits by the callee) or F0; an aggregate through the
 * hidden pointer the caller passes first.  The callee keeps R6-R15 and
 * F8-F15 (the leftmost doublewords of V8-V15; no other vector register),
 * saving GPRs in the 160-byte register save area at the bottom of the
 * caller's frame (R<n> at 8 * n); R15 is the stack pointer, 8-aligned.
 *
 * va_list addresses { long __gpr, __fpr; void *__overflow_arg_area,
 * *__reg_save_area; }: the variadic callee stores R2-R6 and F0/F2/F4/F6 in
 * its caller's register save area, which __reg_save_area addresses.
 *
 * A sibling call restores the registers and the frame, then jumps (JG, or
 * BR R1 for a target in a register): its stack arguments go where the
 * function's own arrived, and it passes nothing in R6, which the epilogue
 * reloads (as GCC does). */

#include "../systemz_internal.h"
#include "../../common/lower_map.h"
#include "../../common/va_cursor.h"

enum {
    ELF_GPR_ARGS = 5,
    ELF_FPR_ARGS = 4,
    ELF_FIRST_GPR_ARG = 2,
    /* A doubleword: an argument's slot; R<n> saves at ELF_SLOT * n,
     * F0/F2/F4/F6 from 128. */
    ELF_SLOT = 8,
    ELF_FPR_SAVE = 128,
    ELF_FIRST_SAVED_GPR = 6,
    ELF_FIRST_SAVED_FPR = 8,
    /* An indirect sibling call's target: not an argument, not restored. */
    ELF_SIBLING_TARGET = 1,
    /* va_list's doublewords, in order. */
    ELF_VA_GPRS = 0,
    ELF_VA_FPRS,
    ELF_VA_OVERFLOW,
    ELF_VA_SAVE,
    ELF_VA_FIELDS
};

/* A call clobbers R0-R5 and R14 (the return address), F0-F7, and of the
 * vector registers V0-V7 and V16-V31; V8-V15 keep only their leftmost
 * doublewords, which are F8-F15. */
#define ELF_CALL_GPR_CLOBBERS (((UINT64_C(1) << ELF_FIRST_SAVED_GPR) - 1) | (UINT64_C(1) << SYSTEMZ_ELF_RETURN_ADDRESS))
#define ELF_CALL_FPR_CLOBBERS ((UINT64_C(1) << ELF_FIRST_SAVED_FPR) - 1)
#define ELF_CALL_VECTOR_PARTIAL (((UINT64_C(1) << (SYSTEMZ_LAST_REG + 1)) - 1) & ~ELF_CALL_FPR_CLOBBERS)
#define ELF_CALL_VECTOR_CLOBBERS (((UINT64_C(1) << SYSTEMZ_VECTOR_REGS) - 1) & ~ELF_CALL_VECTOR_PARTIAL)
/* What a function restores of what it writes: R6-R14 (the return address
 * included); R15 returns with the frame. */
#define ELF_KEPT_GPRS (((UINT32_C(1) << SYSTEMZ_ELF_STACK_POINTER) - 1) & ~((UINT32_C(1) << ELF_FIRST_SAVED_GPR) - 1))

static const int elf_fpr_args[ELF_FPR_ARGS] = {0, 2, 4, 6};

typedef struct {
    int reg;          /* -1: on the stack */
    int64_t offset;   /* the value's byte in the argument area */
} elf_loc_t;

/* The next argument register of a class, or the next doubleword. */
static elf_loc_t elf_assign(systemz_lower_t *lower, bool fp, unsigned bytes)
{
    elf_loc_t loc = {-1, 0};
    if (fp && lower->named_fprs < ELF_FPR_ARGS) {
        loc.reg = elf_fpr_args[lower->named_fprs++];
        return loc;
    }
    if (!fp && lower->named_gprs < ELF_GPR_ARGS) {
        loc.reg = ELF_FIRST_GPR_ARG + (int)lower->named_gprs++;
        return loc;
    }
    loc.offset = lower->named_stack + ELF_SLOT - (bytes < ELF_SLOT ? bytes : ELF_SLOT);
    lower->named_stack += ELF_SLOT;
    return loc;
}

/* What a struct reduces to as clang and GCC classify it: a struct of one
 * member is that member, nested structs unwrapping; arrays and unions do
 * not, and trailing padding is allowed. */
static anvil_type_t *elf_single_element(anvil_type_t *type)
{
    while (type->kind == ANVIL_TYPE_STRUCT && type->data.struc.complete && !type->data.struc.is_union && type->data.struc.num_fields == 1)
        type = type->data.struc.fields[0];
    return type;
}

/* How an aggregate of `type` travels: in one register (*part), or by
 * reference (false).  A struct of one float or double goes in an FPR as a
 * value of the struct's size (the float in an 8-byte struct fills the
 * register's left half, as a float does). */
static bool elf_aggregate_in_register(anvil_type_t *type, anvil_agg_target_t target, anvil_agg_part_t *part)
{
    size_t size = type->size;
    if (size != 1 && size != 2 && size != 4 && size != 8)
        return false;
    anvil_type_t *element = type->kind == ANVIL_TYPE_STRUCT ? elf_single_element(type) : NULL;
    if (element && anvil_type_is_floating(element) && (element->size == 4 || element->size == 8) && size >= 4)
        *part = (anvil_agg_part_t){true, (unsigned)size, 0, 0};
    else
        *part = (anvil_agg_part_t){false, (unsigned)size, 0, (unsigned)(target.word - size)};
    return true;
}

size_t anvil_systemz_aggregate_register_parts(anvil_backend_t *be, anvil_cc_t cc, anvil_type_t *type, bool is_return,
                                              anvil_abi_part_t parts[ANVIL_ABI_MAX_PARTS])
{
    (void)cc;
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    anvil_agg_part_t part;
    if (is_return || !desc || desc->abi_ops->abi != ANVIL_ABI_SYSV || !elf_aggregate_in_register(type, systemz_agg_target(desc), &part))
        return 0;
    return anvil_agg_register_parts(&part, 1, systemz_agg_target(desc), parts);
}

/* An incoming argument as an ordinary virtual register. */
static anvil_mir_vreg_t elf_incoming(systemz_lower_t *lower, elf_loc_t loc, anvil_mir_reg_class_t cls, uint16_t bits, bool is_signed)
{
    anvil_mir_func_t *mir = lower->base.mir;
    anvil_mir_vreg_t value = anvil_mir_add_vreg_typed(mir, cls, bits, is_signed);
    if (value == ANVIL_MIR_NO_VREG)
        return ANVIL_MIR_NO_VREG;
    if (loc.reg < 0)
        return anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, loc.offset) ? value : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t incoming = anvil_mir_add_vreg_typed(mir, cls, bits, is_signed);
    anvil_mir_vreg_t uses[] = {incoming};
    if (incoming == ANVIL_MIR_NO_VREG || !anvil_mir_set_fixed_reg(mir, incoming, loc.reg) || !anvil_mir_set_live_in(mir, incoming, true) ||
        !anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, value, uses, 1))
        return ANVIL_MIR_NO_VREG;
    return value;
}

static bool elf_lower_params(systemz_lower_t *lower)
{
    anvil_func_t *func = lower->base.func;
    anvil_agg_target_t elf_target = systemz_agg_target(lower->desc);
    for (size_t i = 0; i < func->num_params; i++) {
        anvil_value_t *param = func->params[i];
        anvil_agg_part_t part;
        if (anvil_type_func_param_attr(func->type, i) == ANVIL_PARAM_BYVAL && elf_aggregate_in_register(param->type->data.pointee, elf_target, &part)) {
            /* The callee's own copy, filled from the register. */
            anvil_type_t *object_type = param->type->data.pointee;
            anvil_mir_vreg_t object = anvil_agg_frame_object(lower->base.mir, object_type->size, object_type->align, elf_target);
            uint16_t bits = anvil_agg_part_bits(&part, elf_target);
            anvil_mir_vreg_t value = object == ANVIL_MIR_NO_VREG ? ANVIL_MIR_NO_VREG
                                                                  : elf_incoming(lower, elf_assign(lower, part.fp, bits / 8),
                                                                                 part.fp ? ANVIL_MIR_REG_FPR : ANVIL_MIR_REG_GPR, bits, false);
            if (value == ANVIL_MIR_NO_VREG || !anvil_agg_store_part(lower->base.mir, &part, value, object, elf_target) ||
                !anvil_lower_vreg_put(&lower->base.values, param, object))
                return false;
            continue;
        }
        /* A scalar, or the address of an aggregate (SRET, or BYVAL by
         * reference). */
        bool fp = systemz_type_is_fp(param->type);
        uint16_t bits = systemz_bits_for_type(lower->desc, param->type);
        anvil_mir_vreg_t value = elf_incoming(lower, elf_assign(lower, fp, bits / 8), systemz_reg_class_for_type(param->type), bits,
                                              systemz_type_is_signed(param->type));
        if (value == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, value))
            return false;
    }
    lower->base.incoming_stack_bytes = lower->named_stack;
    return true;
}

/* Argument registers a call reads: every GPR and FPR argument register
 * and the call target. */
enum { ELF_MAX_CALL_USES = ELF_GPR_ARGS + ELF_FPR_ARGS + 1 };

typedef struct {
    anvil_mir_vreg_t uses[ELF_MAX_CALL_USES];
    size_t count;
} elf_call_uses_t;

static bool elf_outgoing(systemz_lower_t *lower, elf_loc_t loc, anvil_mir_vreg_t value, elf_call_uses_t *uses)
{
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, value);
    if (!info)
        return false;
    anvil_mir_vreg_t operand[] = {value};
    if (loc.reg < 0)
        return anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, operand, 1, loc.offset);
    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_typed(mir, info->reg_class, info->size_bits, info->is_signed);
    if (fixed == ANVIL_MIR_NO_VREG || uses->count >= ELF_MAX_CALL_USES || !anvil_mir_set_fixed_reg(mir, fixed, loc.reg) ||
        !anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, fixed, operand, 1))
        return false;
    uses->uses[uses->count++] = fixed;
    return true;
}

static bool elf_lower_call(systemz_lower_t *lower, anvil_instr_t *instr)
{
    anvil_value_t *callee = instr->operands[0];
    anvil_type_t *fn_type = anvil_sem_callee_func_type(callee);
    bool direct = anvil_ir_call_is_direct(callee);
    const char *symbol = direct ? anvil_ir_call_symbol(callee) : NULL;
    if (!fn_type || (direct && !symbol))
        return false;
    const anvil_instr_t *sibling_exit = anvil_ir_sibling_exit(&lower->base, instr);
    size_t first_instr = anvil_mir_num_instrs(lower->base.mir);

    /* Calls assign their own argument places. */
    unsigned named_gprs = lower->named_gprs, named_fprs = lower->named_fprs;
    int64_t named_stack = lower->named_stack;
    lower->named_gprs = lower->named_fprs = 0;
    lower->named_stack = 0;
    elf_call_uses_t uses = {{0}, direct ? 0 : 1};   /* [0]: the target */
    anvil_agg_target_t elf_target = systemz_agg_target(lower->desc);
    bool ok = true;
    for (size_t i = 0; ok && i + 1 < instr->num_operands; i++) {
        anvil_value_t *arg = instr->operands[i + 1];
        anvil_mir_vreg_t src = anvil_ir_lower_value(&lower->base, arg);
        ok = src != ANVIL_MIR_NO_VREG;
        if (!ok)
            break;
        if (anvil_call_arg_attr(instr, fn_type, i) == ANVIL_PARAM_BYVAL) {
            anvil_type_t *object = arg->type->data.pointee;
            anvil_agg_part_t part;
            if (elf_aggregate_in_register(object, elf_target, &part)) {
                anvil_mir_vreg_t value = anvil_agg_load_part(lower->base.mir, &part, src, elf_target);
                uint16_t bits = anvil_agg_part_bits(&part, elf_target);
                ok = value != ANVIL_MIR_NO_VREG && elf_outgoing(lower, elf_assign(lower, part.fp, bits / 8), value, &uses);
                continue;
            }
            /* The callee may write its argument: a fresh copy. */
            size_t align = object->align > ELF_SLOT ? object->align : ELF_SLOT;
            anvil_mir_vreg_t copy = anvil_agg_frame_object(lower->base.mir, object->size, align, elf_target);
            ok = copy != ANVIL_MIR_NO_VREG && anvil_agg_copy(lower->base.mir, src, copy, object->size, elf_target);
            src = copy;
        } else if (!systemz_type_is_fp(arg->type)) {
            src = anvil_ir_pointer_width(&lower->base, src, systemz_type_is_signed(arg->type) && arg->type->kind != ANVIL_TYPE_I1);
            ok = src != ANVIL_MIR_NO_VREG;
        }
        const anvil_mir_vreg_info_t *info = ok ? anvil_mir_get_vreg_info(lower->base.mir, src) : NULL;
        ok = info && elf_outgoing(lower, elf_assign(lower, info->reg_class == ANVIL_MIR_REG_FPR, (unsigned)(info->size_bits / 8)), src, &uses);
    }
    bool r6_free = lower->named_gprs < ELF_GPR_ARGS;
    lower->named_gprs = named_gprs;
    lower->named_fprs = named_fprs;
    lower->named_stack = named_stack;
    if (!ok)
        return false;

    anvil_mir_func_t *mir = lower->base.mir;
    bool sibling = sibling_exit && r6_free && anvil_ir_sibling_args_fit(&lower->base, first_instr, 0);
    if (!direct) {
        anvil_mir_vreg_t target = anvil_ir_lower_value(&lower->base, callee);
        if (target == ANVIL_MIR_NO_VREG)
            return false;
        /* A sibling call's target waits in R1, which the epilogue keeps.
         * Its stack arguments may be stored through R1 (elf_emit_call_stack_arg):
         * the copy into R1 comes after them, and R1 is no allocatable register. */
        if (sibling) {
            anvil_mir_vreg_t fixed = systemz_add_vreg_for_type(lower, callee->type);
            anvil_mir_vreg_t copy_uses[] = {target};
            if (fixed == ANVIL_MIR_NO_VREG || !anvil_mir_set_fixed_reg(mir, fixed, ELF_SIBLING_TARGET) ||
                !anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, fixed, copy_uses, 1))
                return false;
            target = fixed;
        }
        uses.uses[0] = target;
    }
    if (sibling)
        return anvil_mir_add_call(mir, ANVIL_MIR_NO_VREG, uses.uses, uses.count, symbol, instr->call_cc, false, 0) && systemz_set_call_clobbers(lower) &&
               anvil_ir_finish_sibling_call(&lower->base, sibling_exit, first_instr, false, 0);
    anvil_type_t *result_type = instr->result ? instr->result->type : NULL;
    anvil_mir_vreg_t call_def = ANVIL_MIR_NO_VREG, result = ANVIL_MIR_NO_VREG;
    if (result_type && result_type->kind != ANVIL_TYPE_VOID) {
        bool fp = systemz_type_is_fp(result_type);
        call_def = systemz_add_vreg_for_type(lower, result_type);
        result = systemz_add_vreg_for_type(lower, result_type);
        if (call_def == ANVIL_MIR_NO_VREG || result == ANVIL_MIR_NO_VREG ||
            !anvil_mir_set_fixed_reg(mir, call_def, fp ? lower->desc->return_fpr : lower->desc->return_gpr))
            return false;
    }
    if (!anvil_mir_add_call(mir, call_def, uses.uses, uses.count, symbol, instr->call_cc, false, 0) || !systemz_set_call_clobbers(lower))
        return false;
    if (call_def == ANVIL_MIR_NO_VREG)
        return true;
    anvil_mir_vreg_t copy_uses[] = {call_def};
    return anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, result, copy_uses, 1) && anvil_lower_vreg_put(&lower->base.values, instr->result, result);
}

static bool elf_lower_return(systemz_lower_t *lower, anvil_value_t *value)
{
    anvil_mir_func_t *mir = lower->base.mir;
    if (!value)
        return anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, NULL, 0);
    anvil_mir_vreg_t src = anvil_ir_lower_value(&lower->base, value);
    if (src == ANVIL_MIR_NO_VREG)
        return false;
    bool fp = systemz_type_is_fp(value->type);
    if (!fp) {
        /* The callee extends an integer result to 64 bits. */
        src = anvil_ir_pointer_width(&lower->base, src, systemz_type_is_signed(value->type) && value->type->kind != ANVIL_TYPE_I1);
        if (src == ANVIL_MIR_NO_VREG)
            return false;
    }
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, src);
    anvil_mir_vreg_t ret = info ? anvil_mir_add_vreg_typed(mir, info->reg_class, info->size_bits, info->is_signed) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t uses[] = {src};
    if (ret == ANVIL_MIR_NO_VREG || !anvil_mir_set_fixed_reg(mir, ret, fp ? lower->desc->return_fpr : lower->desc->return_gpr) ||
        !anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, ret, uses, 1))
        return false;
    uses[0] = ret;
    return anvil_mir_add_instr(mir, ANVIL_MIR_OP_RET, ANVIL_MIR_NO_VREG, uses, 1);
}

/* The cursor: the address of the va_list state, kept in a frame slot. */
static bool elf_lower_va_start(systemz_lower_t *lower, anvil_instr_t *instr)
{
    if (!instr->result || lower->named_stack < 0)
        return false;
    anvil_mir_vreg_t def = systemz_add_vreg_for_type(lower, instr->result->type);
    int slot = anvil_mir_add_frame_slot(lower->base.mir, ELF_VA_FIELDS * ELF_SLOT, ELF_SLOT);
    return def != ANVIL_MIR_NO_VREG && slot >= 0 &&
           anvil_mir_add_va_start(lower->base.mir, def, slot, lower->named_gprs, lower->named_fprs, (size_t)lower->named_stack) &&
           anvil_lower_vreg_put(&lower->base.values, instr->result, def);
}

/* The frame, from the stack pointer up: the callees' register save area
 * and outgoing arguments (when the function calls), the frame slots and
 * spills, the saved FPRs.  R15 bases it, or R11 when dynamic allocation
 * moves R15.  The prologue first saves the allocated registers of R6-R15,
 * the frame's base and the stack pointer when the frame moves it, R14 when
 * a call returns to the function (a sibling call leaves it to its callee),
 * and R2-R6 (with F0/F2/F4/F6) for va_arg in a variadic function;
 * elf_settle adds what the printed code wrote.  A frame slot aligned
 * beyond the stack realigns the frame: R13 keeps the entry's stack
 * pointer, which the register save area, the incoming arguments and the
 * saved FPRs (just below it) are reached from. */
static bool elf_prepare_frame(systemz_emit_t *emit)
{
    const anvil_mir_func_t *mir = emit->mir;
    const systemz_abi_ops_t *abi = emit->desc->abi_ops;
    bool dynamic = anvil_mir_moves_stack_pointer(mir);
    int start = 0, end = 0;
    size_t num_frame, num_spills;
    emit->realign = abi->realigns_frame ? anvil_mir_frame_realignment(mir, 1) : 0;
    emit->entry_reg = emit->realign ? abi->realign_entry_reg : -1;
    /* Out of the pool (MachineIR allocated elsewhere must leave it). */
    if (emit->entry_reg >= 0 && anvil_mir_isel_writes(mir, &emit->isel, ANVIL_MIR_REG_GPR, emit->entry_reg))
        return false;
    uint32_t align = emit->realign ? emit->realign : emit->desc->stack_alignment;
    anvil_mir_slot_rules_t rules = {1, align, 0, emit->desc->stack_alignment, false, 0, 0};
    if (!anvil_mir_outgoing_area(mir, ELF_SLOT, (int)emit->desc->save_area_size, emit->desc->stack_alignment, &start) ||
        !anvil_mir_layout_slots(mir, start, &rules, &emit->frame_offsets, &num_frame, &emit->spill_offsets, &num_spills, &end))
        return false;
    emit->num_frame_offsets = num_frame;
    int saved[SYSTEMZ_LAST_REG + 1];
    size_t count = anvil_mir_isel_saved_registers(mir, &emit->isel, ANVIL_MIR_REG_FPR, emit->desc->alloc_fpr_regs, emit->desc->num_alloc_fpr_regs,
                                                  emit->desc->abi_ops->call_fpr_clobbers, saved);
    emit->saved_fprs = 0;
    for (size_t i = 0; i < count; i++)
        emit->saved_fprs |= (uint16_t)(1u << saved[i]);
    emit->fpr_save_offset = -1;
    if (count && emit->realign)
        emit->fpr_save_offset = -(int)count * ELF_SLOT;
    else if (count && (!anvil_add_align_int(end, 0, ELF_SLOT, &emit->fpr_save_offset) ||
                       !anvil_add_align_int(emit->fpr_save_offset, (int)count * ELF_SLOT, 1, &end)))
        return false;
    /* An image between the register files without LDGR/LGDR: a doubleword
     * of the frame's own, which no other slot, save area or allocation
     * shares. */
    emit->image_temp_offset = -1;
    if (systemz_images_through_memory(emit) &&
        (!anvil_add_align_int(end, 0, ELF_SLOT, &emit->image_temp_offset) || !anvil_add_align_int(emit->image_temp_offset, ELF_SLOT, 1, &end)))
        return false;
    emit->outgoing_values_offset = start;
    emit->outgoing_param_list_offset = -1;
    /* The printer addresses past the frame up to the caller's save area
     * (the saved registers, the call-frame record's canonical address) and
     * the incoming arguments beyond it, at their farthest: every such sum
     * stays within int, checked here once. */
    int reach = 0, top = 0;
    if (!anvil_add_align_int(end, 0, (int)emit->desc->stack_alignment, &emit->frame_size) || !anvil_mir_incoming_area_reach(mir, ELF_SLOT, &reach) ||
        !anvil_add_align_int(emit->frame_size, (int)emit->desc->save_area_size, 1, &top) || !anvil_add_align_int(top, reach, 1, &top))
        return false;
    emit->frame_reg = dynamic ? abi->dynamic_frame_reg : SYSTEMZ_ELF_STACK_POINTER;

    count = anvil_mir_isel_saved_registers(mir, &emit->isel, ANVIL_MIR_REG_GPR, emit->desc->alloc_gpr_regs, emit->desc->num_alloc_gpr_regs,
                                           abi->call_gpr_clobbers, saved);
    emit->saved_gprs = 0;
    for (size_t i = 0; i < count; i++)
        emit->saved_gprs |= UINT32_C(1) << saved[i];
    if (dynamic)
        emit->saved_gprs |= UINT32_C(1) << emit->frame_reg;
    if (emit->realign)
        emit->saved_gprs |= UINT32_C(1) << emit->entry_reg;
    if (emit->frame_size > 0 || dynamic || emit->realign)
        emit->saved_gprs |= UINT32_C(1) << SYSTEMZ_ELF_STACK_POINTER;
    if (anvil_mir_has_returning_call(mir))
        emit->saved_gprs |= UINT32_C(1) << SYSTEMZ_ELF_RETURN_ADDRESS;
    if (anvil_mir_has_op(mir, ANVIL_MIR_OP_VA_START))
        emit->saved_gprs |= ((UINT32_C(1) << ELF_GPR_ARGS) - 1) << ELF_FIRST_GPR_ARG;
    emit->literal_base = false;
    return true;
}

/* The printed code saved what it wrote of R6-R14, and the literal pool's
 * base when it read the pool; otherwise those join the saved registers. */
static bool elf_settle(systemz_emit_t *emit)
{
    uint32_t saved = emit->saved_gprs | (emit->clobbered_gprs & ELF_KEPT_GPRS);
    bool literals = emit->literal_base || emit->num_literals > 0;
    if (literals)
        saved |= UINT32_C(1) << emit->desc->base_reg;
    bool settled = saved == emit->saved_gprs && literals == emit->literal_base;
    emit->saved_gprs = saved;
    emit->literal_base = literals;
    return settled;
}

/* The saved GPRs as one STMG/LMG range: the lowest and the highest (high
 * -1: none). */
static void elf_saved_range(const systemz_emit_t *emit, int *low, int *high)
{
    *low = 0;
    *high = -1;
    for (int reg = SYSTEMZ_LAST_REG; reg >= 0; reg--) {
        if (emit->saved_gprs & (UINT32_C(1) << reg)) {
            *low = reg;
            *high = *high < 0 ? reg : *high;
        }
    }
}

/* The register byte `offset` above the entry's stack pointer is reached
 * from, and *displacement its distance from that register: the frame's
 * base, frame_size below, or the entry register of a realigned frame. */
static int elf_entry_base(const systemz_emit_t *emit, int offset, int *displacement)
{
    *displacement = emit->entry_reg >= 0 ? offset : emit->frame_size + offset;
    return emit->entry_reg >= 0 ? emit->entry_reg : emit->frame_reg;
}

/* The saved FPRs, stored (or loaded) at their frame slots (below the
 * entry's stack pointer in a realigned frame); `temp` bases an offset
 * beyond a displacement.  `records` asks for the stores' call-frame
 * records. */
static void elf_save_fprs(systemz_emit_t *emit, const char *op, int temp, bool records)
{
    int offset = emit->fpr_save_offset, base = emit->frame_reg, save_area = (int)emit->desc->save_area_size;
    /* The canonical frame address's offset from the base. */
    int cfa = emit->entry_reg >= 0 ? save_area : save_area + emit->frame_size;
    if (emit->entry_reg >= 0)
        base = emit->entry_reg;
    for (int reg = ELF_FIRST_SAVED_FPR; reg <= SYSTEMZ_LAST_REG; reg++) {
        if (!(emit->saved_fprs & (1u << reg)))
            continue;
        char operand[SYSTEMZ_OPERAND_CAP];
        const char *mem = systemz_base_operand(emit, base, offset, temp, operand, sizeof(operand));
        systemz_op(emit, op, "%s,%s", systemz_fpr(emit, reg), mem);
        if (records)
            systemz_cfi(emit, "offset %s, %d", systemz_fpr(emit, reg), offset - cfa);
        offset += ELF_SLOT;
    }
}

/* Saves the registers in the caller's register save area (R<n> at 8 * n
 * from the entry's stack pointer, the canonical frame address less the
 * area), then F0/F2/F4/F6 of a variadic function, sets the literal pool's
 * base, allocates the frame (keeping the entry's stack pointer and
 * rounding the new one down to the frame's alignment when it realigns)
 * and saves the FPRs, each step with its call-frame record. */
static void elf_emit_prologue(systemz_emit_t *emit)
{
    const char *sp = systemz_gpr(emit, SYSTEMZ_ELF_STACK_POINTER);
    int save_area = (int)emit->desc->save_area_size, low, high;
    elf_saved_range(emit, &low, &high);
    if (high >= 0) {
        systemz_op(emit, "STMG", "%s,%s,%d(%s)", systemz_gpr(emit, low), systemz_gpr(emit, high), low * ELF_SLOT, sp);
        for (int reg = low; reg <= high; reg++)
            systemz_cfi(emit, "offset %s, %d", systemz_gpr(emit, reg), reg * ELF_SLOT - save_area);
    }
    for (int i = 0; anvil_mir_has_op(emit->mir, ANVIL_MIR_OP_VA_START) && i < ELF_FPR_ARGS; i++)
        systemz_op(emit, "STD", "%s,%d(%s%s)", systemz_fpr(emit, elf_fpr_args[i]), ELF_FPR_SAVE + i * ELF_SLOT, systemz_no_index(emit), sp);
    if (emit->literal_base)
        systemz_emit_establish_base(emit);
    int drop = emit->frame_size;
    if (emit->entry_reg >= 0) {
        systemz_op(emit, "LGR", "%s,%s", systemz_gpr(emit, emit->entry_reg), sp);
        systemz_cfi(emit, "def_cfa_register %s", systemz_gpr(emit, emit->entry_reg));
        drop -= emit->saved_fprs ? emit->fpr_save_offset : 0;
    }
    if (drop > 0) {
        if (systemz_simm16(-drop)) {
            systemz_op(emit, "AGHI", "%s,%d", sp, -drop);
        } else {
            systemz_emit_load_imm(emit, 0, -drop);
            systemz_op(emit, "AGR", "%s,%s", sp, systemz_temp(emit, 0));
        }
        if (emit->entry_reg < 0)
            systemz_cfi(emit, "def_cfa_offset %d", save_area + emit->frame_size);
    }
    if (emit->realign)
        systemz_op(emit, "NILL", "%s,%u", sp, (unsigned)(UINT16_MAX & ~(emit->realign - 1)));
    if (emit->frame_reg != SYSTEMZ_ELF_STACK_POINTER) {
        systemz_op(emit, "LGR", "%s,%s", systemz_gpr(emit, emit->frame_reg), sp);
        if (emit->entry_reg < 0)
            systemz_cfi(emit, "def_cfa_register %s", systemz_gpr(emit, emit->frame_reg));
    }
    elf_save_fprs(emit, "STD", 1, true);
}

/* The FPRs, then the callee's registers (not R2-R5) and the stack pointer
 * from the save area at the entry's R15 + 8 * n.  R14 bases what a
 * displacement does not reach: using it saves it, and the LMG reloads it
 * after (R1 may hold a sibling call's target). */
static void elf_restore_frame(systemz_emit_t *emit)
{
    int low, high;
    elf_saved_range(emit, &low, &high);
    elf_save_fprs(emit, "LD", SYSTEMZ_ELF_RETURN_ADDRESS, false);
    int first = low > ELF_FIRST_SAVED_GPR ? low : ELF_FIRST_SAVED_GPR;
    if (high >= first) {
        int offset, entry = elf_entry_base(emit, 0, &offset);
        const char *base = systemz_gpr(emit, entry);
        if (!systemz_displacement_fits(offset + first * ELF_SLOT, emit->features)) {
            systemz_emit_base_address(emit, SYSTEMZ_ELF_RETURN_ADDRESS, entry, offset);
            offset = 0;
            base = systemz_temp(emit, SYSTEMZ_ELF_RETURN_ADDRESS);
        }
        systemz_op(emit, "LMG", "%s,%s,%d(%s)", systemz_gpr(emit, first), systemz_gpr(emit, high), offset + first * ELF_SLOT, base);
    }
}

static void elf_emit_epilogue(systemz_emit_t *emit)
{
    elf_restore_frame(emit);
    systemz_op(emit, "BR", "%s", systemz_gpr(emit, SYSTEMZ_ELF_RETURN_ADDRESS));
}

/* An incoming stack argument: 160 bytes above the entry's stack pointer
 * (elf_entry_base). */
static void elf_emit_incoming_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    (void)index;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, instr.def);
    if (!info || !instr.has_imm) {
        emit->code.failed = true;
        return;
    }
    char operand[32];
    int offset, base = elf_entry_base(emit, (int)emit->desc->save_area_size + (int)instr.imm, &offset);
    const char *mem = systemz_base_operand(emit, base, offset, SYSTEMZ_ELF_RETURN_ADDRESS, operand, sizeof(operand));
    systemz_emit_narrow_load_prefix(emit, info, instr.def);
    systemz_op(emit, systemz_load_op(emit, info->size_bits, info->reg_class, false), "%s,%s", systemz_vreg_reg_name(emit, instr.def), mem);
    systemz_emit_narrow_load_suffix(emit, info, instr.def);
}

/* An outgoing stack argument: 160 bytes above the stack pointer (past the
 * CPU's displacements, R1 indexes it).  A sibling call's goes where the
 * function's own arrived (one already there was dropped before allocation,
 * anvil_mir_optimize_before_allocation). */
static void elf_emit_call_stack_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, value);
    int64_t offset = instr.has_imm ? (int64_t)emit->desc->save_area_size + instr.imm : -1;
    if (!info || offset < 0 || offset > INT32_MAX) {
        emit->code.failed = true;
        return;
    }
    const char *sp = systemz_gpr(emit, SYSTEMZ_ELF_STACK_POINTER), *reg = systemz_vreg_reg_name(emit, value);
    if (instr.tail) {
        char operand[SYSTEMZ_OPERAND_CAP];
        int displacement, base = elf_entry_base(emit, (int)offset, &displacement);
        const char *mem = systemz_base_operand(emit, base, displacement, 1, operand, sizeof(operand));
        systemz_op(emit, systemz_store_op(emit, info->size_bits, info->reg_class, false), "%s,%s", reg, mem);
        return;
    }
    if (systemz_displacement_fits(offset, emit->features)) {
        const char *op = systemz_store_op(emit, info->size_bits, info->reg_class, !systemz_short_displacement(offset));
        systemz_op(emit, op, "%s,%lld(%s%s)", reg, (long long)offset, systemz_no_index(emit), sp);
        return;
    }
    systemz_emit_load_imm(emit, 1, offset);
    systemz_op(emit, systemz_store_op(emit, info->size_bits, info->reg_class, false), "%s,0(%s,%s)", reg, systemz_temp(emit, 1), sp);
}

/* A call, or a sibling call: the frame restored, then a jump. */
static void elf_emit_call(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    if (instr.symbol) {
        char name[SYSTEMZ_SYMBOL_CAP];
        if (!systemz_emit_symbol_name(emit, name, sizeof(name), instr.symbol)) {
            emit->code.failed = true;
            return;
        }
        if (instr.tail) {
            elf_restore_frame(emit);
            systemz_far_branch(emit, SYSTEMZ_CC_ANY, name);
            return;
        }
        systemz_op(emit, "BRASL", "%s,%s", systemz_temp(emit, SYSTEMZ_ELF_RETURN_ADDRESS), name);
        return;
    }
    anvil_mir_vreg_t callee = instr.num_uses > 0 ? anvil_mir_get_instr_use(emit->mir, index, 0) : ANVIL_MIR_NO_VREG;
    /* BASR and BR with R0 do not branch. */
    if (callee == ANVIL_MIR_NO_VREG || systemz_phys_reg(emit, callee) == 0 || (instr.tail && systemz_phys_reg(emit, callee) != ELF_SIBLING_TARGET)) {
        emit->code.failed = true;
        return;
    }
    if (instr.tail) {
        elf_restore_frame(emit);
        systemz_op(emit, "BR", "%s", systemz_vreg_reg_name(emit, callee));
        return;
    }
    systemz_op(emit, "BASR", "%s,%s", systemz_temp(emit, SYSTEMZ_ELF_RETURN_ADDRESS), systemz_vreg_reg_name(emit, callee));
}

/* The stack pointer moves down by the rounded size; the new storage lies
 * above the area calls use at its bottom (its address through R1 when LA's
 * displacement does not reach past that area). */
static void elf_emit_dynamic_alloca(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t count)
{
    const char *dst = systemz_vreg_reg_name(emit, instr.def), *sp = systemz_gpr(emit, SYSTEMZ_ELF_STACK_POINTER);
    int align = (int)emit->desc->stack_alignment;
    systemz_op(emit, "LGR", "%s,%s", systemz_temp(emit, 0), systemz_vreg_reg_name(emit, count));
    systemz_emit_scaled_count(emit, systemz_temp(emit, 0), (long long)instr.imm);
    systemz_op(emit, "AGHI", "%s,%d", systemz_temp(emit, 0), align - 1);
    systemz_op(emit, "NILL", "%s,%u", systemz_temp(emit, 0), (unsigned)(UINT16_MAX & ~(align - 1)));
    systemz_op(emit, "SGR", "%s,%s", sp, systemz_temp(emit, 0));
    if (systemz_short_displacement(emit->outgoing_values_offset)) {
        systemz_load_address(emit, dst, emit->outgoing_values_offset, NULL, sp);
        return;
    }
    systemz_emit_load_imm(emit, 1, emit->outgoing_values_offset);
    systemz_load_address(emit, dst, 0, systemz_temp(emit, 1), sp);
}

/* The stack pointer copied out, or set back (the area calls use at its
 * bottom then the one in place when it was saved). */
static void elf_emit_stack_extent(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t extent)
{
    const char *reg = systemz_vreg_reg_name(emit, extent), *sp = systemz_gpr(emit, SYSTEMZ_ELF_STACK_POINTER);
    if (instr.op == ANVIL_MIR_OP_STACK_SAVE)
        systemz_op(emit, "LGR", "%s,%s", reg, sp);
    else
        systemz_op(emit, "LGR", "%s,%s", sp, reg);
}

/* Fills the state (named registers taken, the overflow area past the
 * named stack arguments, the caller's register save area) and points the
 * cursor at it. */
static void elf_emit_va_start(systemz_emit_t *emit, anvil_mir_instr_info_t instr)
{
    if (instr.frame_slot < 0 || instr.named_gpr > ELF_GPR_ARGS || instr.named_fpr > ELF_FPR_ARGS || instr.named_stack_bytes > INT32_MAX) {
        emit->code.failed = true;
        return;
    }
    int state = emit->frame_offsets[instr.frame_slot];
    char operand[32];
    systemz_emit_load_imm(emit, 0, instr.named_gpr);
    systemz_op(emit, "STG", "%s,%s", systemz_temp(emit, 0), systemz_frame_operand(emit, state + ELF_VA_GPRS * ELF_SLOT, 1, operand, sizeof(operand)));
    systemz_emit_load_imm(emit, 0, instr.named_fpr);
    systemz_op(emit, "STG", "%s,%s", systemz_temp(emit, 0), systemz_frame_operand(emit, state + ELF_VA_FPRS * ELF_SLOT, 1, operand, sizeof(operand)));
    int offset, base = elf_entry_base(emit, (int)emit->desc->save_area_size + (int)instr.named_stack_bytes, &offset);
    systemz_emit_base_address(emit, 0, base, offset);
    systemz_op(emit, "STG", "%s,%s", systemz_temp(emit, 0), systemz_frame_operand(emit, state + ELF_VA_OVERFLOW * ELF_SLOT, 1, operand, sizeof(operand)));
    base = elf_entry_base(emit, 0, &offset);
    systemz_emit_base_address(emit, 0, base, offset);
    systemz_op(emit, "STG", "%s,%s", systemz_temp(emit, 0), systemz_frame_operand(emit, state + ELF_VA_SAVE * ELF_SLOT, 1, operand, sizeof(operand)));
    systemz_emit_frame_address(emit, systemz_phys_reg(emit, instr.def), state);
}

/* va_arg's state as an IR type: the va_list's doublewords. */
static anvil_type_t *elf_va_state_type(anvil_ctx_t *ctx)
{
    anvil_type_t *pointer = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_type_t *fields[ELF_VA_FIELDS] = {[ELF_VA_GPRS] = anvil_type_i64(ctx), [ELF_VA_FPRS] = anvil_type_i64(ctx), [ELF_VA_OVERFLOW] = pointer,
                                           [ELF_VA_SAVE] = pointer};
    return anvil_type_struct(ctx, NULL, fields, ELF_VA_FIELDS);
}

/* The address of the next argument in a register class: its save-area
 * slot while registers of the class remain, else the next overflow
 * doubleword; the value at `reg_skip` / `stack_skip` within. */
static anvil_value_t *elf_va_next(anvil_ctx_t *ctx, anvil_value_t *state, bool fp, unsigned reg_skip, unsigned stack_skip)
{
    anvil_va_save_area_rules_t rules = {
        .state = elf_va_state_type(ctx),
        .count_field = fp ? ELF_VA_FPRS : ELF_VA_GPRS,
        .overflow_field = ELF_VA_OVERFLOW,
        .save_field = ELF_VA_SAVE,
        .registers = fp ? ELF_FPR_ARGS : ELF_GPR_ARGS,
        .taken = 1,
        .register_bytes = ELF_SLOT,
        .save_offset = fp ? ELF_FPR_SAVE : ELF_FIRST_GPR_ARG * ELF_SLOT,
        .register_skip = reg_skip,
        .stack_bytes = ELF_SLOT,
        .stack_align = 0,
        .stack_skip = stack_skip,
    };
    return rules.state ? anvil_va_save_area_next(ctx, &rules, state) : NULL;
}

static anvil_value_t *elf_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    anvil_ctx_t *ctx = be->ctx;
    anvil_type_t *pointer = anvil_type_ptr(ctx, anvil_type_i8(ctx));
    anvil_type_t *state_type = elf_va_state_type(ctx);
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    if (!state_type || !desc || !anvil_types_equal(storage->type, anvil_type_ptr(ctx, pointer)) || !anvil_va_arg_type_ok(type)) {
        anvil_set_error(ctx, ANVIL_ERR_INVALID_TYPE, "s390x va_arg requires an i8** cursor and a scalar or a sized aggregate");
        return NULL;
    }
    anvil_value_t *state = anvil_build_bitcast(ctx, anvil_build_load(ctx, pointer, storage, "va.state.pointer"), anvil_type_ptr(ctx, state_type),
                                               "va.state");
    bool aggregate = type->kind == ANVIL_TYPE_STRUCT || type->kind == ANVIL_TYPE_ARRAY;
    anvil_agg_part_t part = {false, (unsigned)type->size, 0, 0};
    if (aggregate && !elf_aggregate_in_register(type, systemz_agg_target(desc), &part)) {
        /* By reference: the argument is the copy's address. */
        anvil_value_t *slot = elf_va_next(ctx, state, false, 0, 0);
        anvil_value_t *object = slot ? anvil_build_load(ctx, pointer, anvil_build_bitcast(ctx, slot, anvil_type_ptr(ctx, pointer), "va.reference.slot"),
                                                        "va.reference")
                                     : NULL;
        return object ? anvil_build_bitcast(ctx, object, anvil_type_ptr(ctx, type), name) : NULL;
    }
    bool fp = aggregate ? part.fp : systemz_type_is_fp(type);
    /* A float fills the high half of its FPR (its saved doubleword's
     * start) but the end of a stack doubleword; integers end both. */
    unsigned stack_skip = type->size < ELF_SLOT ? (unsigned)(ELF_SLOT - type->size) : 0;
    unsigned reg_skip = fp ? 0 : stack_skip;
    anvil_value_t *address = elf_va_next(ctx, state, fp, reg_skip, stack_skip);
    return address ? anvil_build_bitcast(ctx, address, anvil_type_ptr(ctx, type), name) : NULL;
}

static bool elf_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor)
{
    return anvil_va_state_copy_into(be->ctx, elf_va_state_type(be->ctx), destination, cursor, "s390x");
}

static anvil_value_t *elf_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name)
{
    return anvil_va_state_copy(be->ctx, elf_va_state_type(be->ctx), cursor, "s390x", name);
}

const systemz_abi_ops_t systemz_elf64_abi_ops = {
    .name = "Linux s390x ELF",
    .abi = ANVIL_ABI_SYSV,
    .cc = ANVIL_CC_SYSV,
    .parameter_list = false,
    .incoming_args_reloadable = true,
    .dynamic_frame_reg = SYSTEMZ_ELF_FRAME_POINTER,
    .realign_entry_reg = SYSTEMZ_ELF_ENTRY_POINTER,
    .realigns_frame = true,
    .required_features = ANVIL_FEATURE_ZARCH_IMMREL,
    .call_gpr_clobbers = ELF_CALL_GPR_CLOBBERS,
    .call_fpr_clobbers = ELF_CALL_FPR_CLOBBERS,
    .call_vector_clobbers = ELF_CALL_VECTOR_CLOBBERS,
    .call_vector_partial = ELF_CALL_VECTOR_PARTIAL,
    .overflow_masked = true,
    .sret_returns_address = false,
    .pair_low_gpr = -1,
    .sibling_calls = true,
    .mem_routines = true,
    .lower_params = elf_lower_params,
    .lower_call = elf_lower_call,
    .lower_return = elf_lower_return,
    .lower_va_start = elf_lower_va_start,
    .prepare_frame = elf_prepare_frame,
    .settle = elf_settle,
    .emit_prologue = elf_emit_prologue,
    .emit_epilogue = elf_emit_epilogue,
    .emit_incoming_arg = elf_emit_incoming_arg,
    .emit_call_stack_arg = elf_emit_call_stack_arg,
    .emit_call = elf_emit_call,
    .emit_dynamic_alloca = elf_emit_dynamic_alloca,
    .emit_stack_extent = elf_emit_stack_extent,
    .emit_va_start = elf_emit_va_start,
    .build_va_arg = elf_build_va_arg,
    .build_va_copy = elf_build_va_copy,
    .build_va_copy_into = elf_build_va_copy_into,
    .runtime_helpers = &anvil_libgcc_helpers,
};
