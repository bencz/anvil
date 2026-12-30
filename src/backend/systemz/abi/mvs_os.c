/* The standard OS linkage of MVS and z/OS (doc/MAINFRAME.md, "The OS
 * linkage of MVS and z/OS"), printed for HLASM or Assembler XF.
 *
 * Registers: R13 addresses the caller's save area, R14 the return address,
 * R15 the entry point on entry and the result on return (F0 a floating
 * result; a 64-bit integer under 31 bits returns its high word in R15 and
 * its low word in R0), R1 the parameter list.  The callee saves R14-R12 in
 * the caller's save area (STM 14,12,12(13); STMG 14,12,8(13) into the
 * F4SA of the 64-bit form), chains its own save area to it (back chain in
 * its own area, forward chain in the caller's) and returns with R13
 * restored and R0-R12 and R14 reloaded.  F8-F15 survive calls (LE's and
 * Metal C's rule; S/370 and S/370-XA have F0-F6 alone, all of them
 * volatile).
 *
 * Storage: the frame (save area first) starts at the next available byte
 * (NAB) the caller leaves in its own frame: at byte 76 under 24 and 31
 * bits, where GCCMVS, PDPCLIB and LE keep it; in the F4SA's forward-chain
 * doubleword (byte 136) under 64 bits, where Metal C keeps it.  The callee
 * stores its own NAB there for its callees; a dynamic allocation takes
 * storage at the NAB and moves it.  The outermost caller (PDPCLIB's
 * @@CRT0, LE, or a driver of the program's own) provides the first NAB.
 *
 * Parameter lists (ANVIL_CC_MVS_OS): R1 addresses the arguments' values,
 * each in slots of a pointer's width (an integer narrower than a slot
 * extended to it; a float or a narrower aggregate at the slot's end; a
 * double and a word pair in two slots under 31 bits; an aggregate by value
 * in as many slots as it fills), as GCCMVS, JCC and Metal C pass them.
 * Under ANVIL_CC_MVS_OS_REF R1 addresses a list of the arguments'
 * addresses (an aggregate's that of a copy made for the call), the last
 * with its high-order bit set under 24 and 31 bits, as the CALL macro's
 * VL, COBOL and PL/I pass them; such a function takes no variable
 * arguments.  An aggregate result goes to the storage whose address the
 * caller passes in R0, which the callee also returns in R15. */

#include "../systemz_internal.h"
#include "../../common/va_cursor.h"

/* The save area's words by form: back and forward chains, R14's and R0's
 * slots, and the frame word holding the NAB; the 64-bit F4SA also holds
 * C'F4SA' at byte 4. */
typedef struct {
    int back, forward, r14, r0, nab;
    bool format_4;
} os_save_area_t;

static const os_save_area_t os_save_area_31 = {4, 8, 12, 20, 76, false};
static const os_save_area_t os_save_area_64 = {128, 136, 8, 24, 136, true};

/* C'F4SA' in EBCDIC. */
enum { OS_F4SA_ID = 0xC6F4E2C1, OS_F4SA_ID_OFFSET = 4 };

/* The parameter list's end-of-list bit (24 and 31 bits). */
#define OS_LIST_END UINT32_C(0x80000000)

static const os_save_area_t *os_save_area(const anvil_mainframe_target_desc_t *desc)
{
    return desc->has_64bit_gprs ? &os_save_area_64 : &os_save_area_31;
}

static bool os_reference(const systemz_lower_t *lower, anvil_cc_t cc)
{
    return cc == lower->desc->abi_ops->reference_cc;
}

static int64_t os_round_slot(int64_t bytes, unsigned slot)
{
    return (bytes + (int64_t)slot - 1) / (int64_t)slot * (int64_t)slot;
}

/* R1 or R0 on entry, as an ordinary register. */
static anvil_mir_vreg_t os_entry_register(systemz_lower_t *lower, int reg)
{
    anvil_mir_func_t *mir = lower->base.mir;
    uint16_t bits = (uint16_t)(lower->desc->ptr_size * 8);
    anvil_mir_vreg_t fixed = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, bits, false);
    anvil_mir_vreg_t copy = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, bits, false);
    anvil_mir_vreg_t uses[] = {fixed};
    if (fixed == ANVIL_MIR_NO_VREG || copy == ANVIL_MIR_NO_VREG || !anvil_mir_set_fixed_reg(mir, fixed, reg) || !anvil_mir_set_live_in(mir, fixed, true) ||
        !anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, copy, uses, 1))
        return ANVIL_MIR_NO_VREG;
    return copy;
}

/* base + offset in a new register. */
static anvil_mir_vreg_t os_offset(systemz_lower_t *lower, anvil_mir_vreg_t base, int64_t offset)
{
    anvil_mir_func_t *mir = lower->base.mir;
    uint16_t bits = (uint16_t)(lower->desc->ptr_size * 8);
    anvil_mir_vreg_t amount = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, bits, false);
    anvil_mir_vreg_t sum = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, bits, false);
    anvil_mir_vreg_t uses[] = {base, amount};
    if (amount == ANVIL_MIR_NO_VREG || sum == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, amount, offset) ||
        !anvil_mir_add_instr(mir, ANVIL_MIR_OP_ADD, sum, uses, 2))
        return ANVIL_MIR_NO_VREG;
    return sum;
}

/* `value` with the bits of `mask` cleared (AND ~mask) or set (OR mask). */
static anvil_mir_vreg_t os_list_bit(systemz_lower_t *lower, anvil_mir_vreg_t value, bool set)
{
    anvil_mir_func_t *mir = lower->base.mir;
    anvil_mir_vreg_t mask = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t result = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t uses[] = {value, mask};
    int64_t bits = set ? (int64_t)OS_LIST_END : (int64_t)(OS_LIST_END - 1);
    if (mask == ANVIL_MIR_NO_VREG || result == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, mask, bits) ||
        !anvil_mir_add_instr(mir, set ? ANVIL_MIR_OP_OR : ANVIL_MIR_OP_AND, result, uses, 2))
        return ANVIL_MIR_NO_VREG;
    return result;
}

static bool os_fail(systemz_lower_t *lower, const char *message)
{
    anvil_func_t *func = lower->base.func;
    if (func->parent && func->parent->ctx)
        anvil_set_error(func->parent->ctx, ANVIL_ERR_CODEGEN, "%s: %s", func->name ? func->name : "<anon>", message);
    return false;
}

/* A parameter under ANVIL_CC_MVS_OS_REF: its list entry is its address. */
static bool os_reference_param(systemz_lower_t *lower, anvil_value_t *param, anvil_param_attr_t attr, int64_t entry)
{
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mainframe_target_desc_t *desc = lower->desc;
    uint16_t bits = (uint16_t)(desc->ptr_size * 8);
    anvil_mir_vreg_t address = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, bits, false);
    if (address == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, address, entry))
        return false;
    if (!desc->has_64bit_gprs && (address = os_list_bit(lower, address, false)) == ANVIL_MIR_NO_VREG)
        return false;
    if (attr == ANVIL_PARAM_BYVAL)
        return anvil_lower_vreg_put(&lower->base.values, param, address);
    if (systemz_needs_pair(lower, param->type)) {
        anvil_wide_pair_t pair = {anvil_agg_load(mir, ANVIL_MIR_REG_GPR, 32, address, 0), anvil_agg_load(mir, ANVIL_MIR_REG_GPR, 32, address, 4)};
        return pair.hi != ANVIL_MIR_NO_VREG && pair.lo != ANVIL_MIR_NO_VREG && anvil_lower_wide_put(&lower->base.pairs, param, pair);
    }
    anvil_mir_vreg_t value = systemz_add_vreg_for_type(lower, param->type);
    anvil_mir_vreg_t uses[] = {address};
    return value != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, value, uses, 1) && anvil_lower_vreg_put(&lower->base.values, param, value);
}

static bool os_lower_params(systemz_lower_t *lower)
{
    anvil_func_t *func = lower->base.func;
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mainframe_target_desc_t *desc = lower->desc;
    unsigned slot = desc->ptr_size;
    bool reference = os_reference(lower, func->type->data.func.cc), variadic = func->type->data.func.variadic;
    if (reference && variadic)
        return os_fail(lower, "a function of the OS linkage's address lists takes no variable arguments");
    /* R1 on entry, kept where an argument's address or the variable
     * arguments' start depend on it. */
    anvil_mir_vreg_t list = ANVIL_MIR_NO_VREG;
    bool needs_list = variadic;
    for (size_t i = 0; !reference && i < func->num_params; i++)
        needs_list = needs_list || anvil_type_func_param_attr(func->type, i) == ANVIL_PARAM_BYVAL;
    if (needs_list && (list = os_entry_register(lower, desc->param_list_reg)) == ANVIL_MIR_NO_VREG)
        return false;

    int64_t offset = 0;
    for (size_t i = 0; i < func->num_params; i++) {
        anvil_value_t *param = func->params[i];
        anvil_param_attr_t attr = anvil_type_func_param_attr(func->type, i);
        if (attr == ANVIL_PARAM_SRET) {
            /* The result's storage arrives in R0. */
            anvil_mir_vreg_t pointer = os_entry_register(lower, 0);
            if (pointer == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, pointer))
                return false;
            lower->sret_pointer = pointer;
            continue;
        }
        if (reference) {
            if (!os_reference_param(lower, param, attr, offset))
                return false;
            offset += slot;
            continue;
        }
        if (attr == ANVIL_PARAM_BYVAL) {
            anvil_type_t *object = param->type->data.pointee;
            int64_t skip = object->size < slot ? (int64_t)(slot - object->size) : 0;
            anvil_mir_vreg_t address = os_offset(lower, list, offset + skip);
            if (address == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, address))
                return false;
            offset += os_round_slot((int64_t)object->size, slot);
            continue;
        }
        if (systemz_needs_pair(lower, param->type)) {
            anvil_wide_pair_t pair;
            if (!anvil_wide_new(mir, systemz_type_is_u64(param->type), &pair) ||
                !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, pair.hi, offset) ||
                !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, pair.lo, offset + 4) || !anvil_lower_wide_put(&lower->base.pairs, param, pair))
                return false;
            offset += 8;
            continue;
        }
        anvil_mir_vreg_t value = systemz_add_vreg_for_type(lower, param->type);
        const anvil_mir_vreg_info_t *info = value != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, value) : NULL;
        if (!info || info->reg_class == ANVIL_MIR_REG_VECTOR)
            return info ? os_fail(lower, "the OS linkage passes no vector argument") : false;
        int64_t bytes = anvil_mir_size_bytes(info->size_bits);
        int64_t skip = bytes < (int64_t)slot ? (int64_t)slot - bytes : 0;
        if (!anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, offset + skip) || !anvil_lower_vreg_put(&lower->base.values, param, value))
            return false;
        offset += os_round_slot(bytes, slot);
    }
    lower->base.incoming_stack_bytes = offset;
    if (variadic && (lower->va_base = os_offset(lower, list, offset)) == ANVIL_MIR_NO_VREG)
        return false;
    return true;
}

typedef struct {
    anvil_mir_vreg_t *values;
    int64_t *offsets;
    size_t count, capacity;
} os_args_t;

static bool os_add_arg(os_args_t *args, anvil_mir_vreg_t value, int64_t offset)
{
    if (value == ANVIL_MIR_NO_VREG)
        return false;
    if (args->count == args->capacity) {
        size_t capacity = args->capacity ? args->capacity * 2 : 8;
        anvil_mir_vreg_t *values = realloc(args->values, capacity * sizeof(*values));
        if (!values)
            return false;
        args->values = values;
        int64_t *offsets = realloc(args->offsets, capacity * sizeof(*offsets));
        if (!offsets)
            return false;
        args->offsets = offsets;
        args->capacity = capacity;
    }
    args->values[args->count] = value;
    args->offsets[args->count++] = offset;
    return true;
}

/* An aggregate by value in the list from byte `offset`: one narrower than a
 * slot at the slot's end; a larger one copied in place, word by word and its
 * tail in the widest pieces that fit (list entries need no alignment). */
static bool os_aggregate_arg(systemz_lower_t *lower, os_args_t *args, anvil_mir_vreg_t object, size_t size, int64_t offset)
{
    anvil_agg_target_t target = systemz_agg_target(lower->desc);
    if (size < target.word) {
        anvil_agg_part_t part = {false, (unsigned)size, 0, (unsigned)(target.word - size)};
        return os_add_arg(args, anvil_agg_load_part(lower->base.mir, &part, object, target), offset);
    }
    for (size_t at = 0; at < size;) {
        size_t piece = target.word;
        while (piece > size - at)
            piece /= 2;
        anvil_mir_vreg_t value = anvil_agg_load(lower->base.mir, ANVIL_MIR_REG_GPR, (uint16_t)(piece * 8), object, (int64_t)at);
        if (!os_add_arg(args, value, offset + (int64_t)at))
            return false;
        at += piece;
    }
    return true;
}

/* The address of a copy of an argument made for the call (an address list
 * entry). */
static anvil_mir_vreg_t os_argument_copy(systemz_lower_t *lower, anvil_value_t *arg, anvil_param_attr_t attr, anvil_mir_vreg_t value)
{
    anvil_mir_func_t *mir = lower->base.mir;
    anvil_agg_target_t target = systemz_agg_target(lower->desc);
    if (attr == ANVIL_PARAM_BYVAL) {
        anvil_type_t *object = arg->type->data.pointee;
        anvil_mir_vreg_t copy = anvil_agg_frame_object(mir, object->size, object->align, target);
        return copy != ANVIL_MIR_NO_VREG && anvil_agg_copy(mir, value, copy, object->size, target) ? copy : ANVIL_MIR_NO_VREG;
    }
    if (systemz_needs_pair(lower, arg->type)) {
        anvil_wide_pair_t pair;
        anvil_mir_vreg_t copy = anvil_agg_frame_object(mir, 8, 8, target);
        return copy != ANVIL_MIR_NO_VREG && anvil_ir_value_pair(&lower->base, arg, &pair) && anvil_agg_store(mir, pair.hi, copy, 0) &&
                       anvil_agg_store(mir, pair.lo, copy, 4)
                   ? copy
                   : ANVIL_MIR_NO_VREG;
    }
    anvil_mir_vreg_t copy = anvil_agg_frame_object(mir, arg->type->size ? arg->type->size : lower->desc->ptr_size, 8, target);
    return copy != ANVIL_MIR_NO_VREG && anvil_agg_store(mir, value, copy, 0) ? copy : ANVIL_MIR_NO_VREG;
}

static bool os_lower_call(systemz_lower_t *lower, anvil_instr_t *instr)
{
    anvil_mir_func_t *mir = lower->base.mir;
    const anvil_mainframe_target_desc_t *desc = lower->desc;
    unsigned slot = desc->ptr_size;
    anvil_value_t *callee_value = instr->operands[0];
    anvil_type_t *fn_type = anvil_sem_callee_func_type(callee_value);
    if (!fn_type)
        return false;
    bool reference = os_reference(lower, instr->call_cc);
    os_args_t args = {0};
    anvil_mir_vreg_t result_storage = ANVIL_MIR_NO_VREG;
    int64_t offset = 0;
    bool ok = true;
    /* Every value first: materializing one may append MIR, a call's
     * included. */
    for (size_t i = 0; ok && i + 1 < instr->num_operands; i++) {
        anvil_value_t *arg = instr->operands[i + 1];
        anvil_param_attr_t attr = anvil_call_arg_attr(instr, fn_type, i);
        bool pair = systemz_needs_pair(lower, arg->type);
        anvil_mir_vreg_t value = pair ? ANVIL_MIR_NO_VREG : anvil_ir_lower_value(&lower->base, arg);
        ok = pair || value != ANVIL_MIR_NO_VREG;
        if (!ok)
            break;
        if (attr == ANVIL_PARAM_SRET) {
            result_storage = value;
            continue;
        }
        if (reference) {
            ok = os_add_arg(&args, os_argument_copy(lower, arg, attr, value), offset);
            offset += slot;
            continue;
        }
        if (attr == ANVIL_PARAM_BYVAL) {
            size_t size = arg->type->data.pointee->size;
            ok = os_aggregate_arg(lower, &args, value, size, offset);
            offset += os_round_slot((int64_t)size, slot);
            continue;
        }
        if (pair) {
            anvil_wide_pair_t words;
            ok = anvil_ir_value_pair(&lower->base, arg, &words) && os_add_arg(&args, words.hi, offset) && os_add_arg(&args, words.lo, offset + 4);
            offset += 8;
            continue;
        }
        if (!systemz_type_is_fp(arg->type))
            value = anvil_ir_pointer_width(&lower->base, value, systemz_type_is_signed(arg->type) && arg->type->kind != ANVIL_TYPE_I1);
        const anvil_mir_vreg_info_t *info = value != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, value) : NULL;
        ok = info && info->reg_class != ANVIL_MIR_REG_VECTOR;
        if (!ok)
            break;
        int64_t bytes = anvil_mir_size_bytes(info->size_bits);
        ok = os_add_arg(&args, value, offset + (bytes < (int64_t)slot ? (int64_t)slot - bytes : 0));
        offset += os_round_slot(bytes, slot);
    }
    if (ok && reference && args.count && !desc->has_64bit_gprs)
        ok = (args.values[args.count - 1] = os_list_bit(lower, args.values[args.count - 1], true)) != ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t callee = ANVIL_MIR_NO_VREG;
    if (ok && callee_value->kind != ANVIL_VAL_FUNC)
        ok = (callee = anvil_ir_lower_value(&lower->base, callee_value)) != ANVIL_MIR_NO_VREG;
    for (size_t i = 0; ok && i < args.count; i++) {
        anvil_mir_vreg_t uses[] = {args.values[i]};
        ok = anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_CALL_STACK_ARG, ANVIL_MIR_NO_VREG, uses, 1, args.offsets[i]);
    }
    free(args.values);
    free(args.offsets);
    /* The result's storage goes in R0 last: R0 is a printing temporary. */
    anvil_mir_vreg_t hidden = ANVIL_MIR_NO_VREG;
    if (ok && result_storage != ANVIL_MIR_NO_VREG) {
        anvil_mir_vreg_t uses[] = {result_storage};
        hidden = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, (uint16_t)(slot * 8), false);
        ok = hidden != ANVIL_MIR_NO_VREG && anvil_mir_set_fixed_reg(mir, hidden, 0) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, hidden, uses, 1);
    }
    return ok && systemz_lower_call_result(lower, instr, callee, hidden);
}

/* The frame from R13: the save area, the NAB word and the image
 * temporary (the descriptor's fp_temp_offset), the outgoing argument values
 * from local_area_offset (R1 addresses them for a call), the frame slots
 * and spills, the saved FPRs. */
static bool os_prepare_frame(systemz_emit_t *emit)
{
    const anvil_mir_func_t *mir = emit->mir;
    const anvil_mainframe_target_desc_t *desc = emit->desc;
    emit->frame_reg = desc->save_area_reg;
    emit->entry_reg = -1;
    emit->image_temp_offset = (int)desc->fp_temp_offset;
    int outgoing = 0, start = 0, end = 0;
    size_t num_frame, num_spills, num_instrs = anvil_mir_num_instrs(mir);
    anvil_mir_slot_rules_t rules = {1, desc->stack_alignment, 0, desc->stack_alignment, false, 0, 0};
    if (!anvil_mir_outgoing_area(mir, desc->ptr_size, 0, desc->stack_alignment, &outgoing) ||
        !anvil_add_align_int((int)desc->local_area_offset, outgoing, 1, &start) ||
        !anvil_mir_layout_slots(mir, start, &rules, &emit->frame_offsets, &num_frame, &emit->spill_offsets, &num_spills, &end))
        return false;
    emit->num_frame_offsets = num_frame;
    emit->outgoing_values_offset = (int)desc->local_area_offset;
    emit->outgoing_param_list_offset = (int)desc->local_area_offset;

    /* A call with arguments loads R1 (systemz_mvs_emit_call). */
    emit->call_arg_counts = anvil_ctx_calloc(emit->ctx, num_instrs ? num_instrs : 1, sizeof(*emit->call_arg_counts));
    if (!emit->call_arg_counts)
        return false;
    size_t pending = 0;
    for (size_t i = 0; i < num_instrs; i++) {
        anvil_mir_instr_info_t instr;
        if (!anvil_mir_get_instr_info(mir, i, &instr))
            return false;
        if (instr.op == ANVIL_MIR_OP_CALL_STACK_ARG)
            pending++;
        else if (instr.op == ANVIL_MIR_OP_CALL) {
            emit->call_arg_counts[i] = pending;
            pending = 0;
        }
    }

    int saved[SYSTEMZ_LAST_REG + 1];
    size_t count = anvil_mir_isel_saved_registers(mir, &emit->isel, ANVIL_MIR_REG_FPR, desc->alloc_fpr_regs, desc->num_alloc_fpr_regs,
                                                  desc->abi_ops->call_fpr_clobbers, saved);
    emit->saved_fprs = 0;
    for (size_t i = 0; i < count; i++)
        emit->saved_fprs |= (uint16_t)(1u << saved[i]);
    emit->fpr_save_offset = -1;
    if (count && (!anvil_add_align_int(end, 0, SYSTEMZ_FPR_BYTES, &emit->fpr_save_offset) ||
                  !anvil_add_align_int(emit->fpr_save_offset, (int)count * SYSTEMZ_FPR_BYTES, 1, &end)))
        return false;
    return anvil_add_align_int(end, 0, (int)desc->stack_alignment, &emit->frame_size);
}

static void os_save_fprs(systemz_emit_t *emit, const char *op)
{
    int offset = emit->fpr_save_offset;
    for (int reg = 0; reg <= SYSTEMZ_LAST_REG; reg++) {
        if (!(emit->saved_fprs & (1u << reg)))
            continue;
        char operand[SYSTEMZ_OPERAND_CAP];
        systemz_op(emit, op, "%s,%s", systemz_fpr(emit, reg), systemz_frame_operand(emit, offset, 14, operand, sizeof(operand)));
        offset += SYSTEMZ_FPR_BYTES;
    }
}

/* R14-R12 into the caller's save area, the literal pool's base from R15,
 * then the frame at the caller's NAB chained both ways and the NAB past
 * it.  R0 and R1 keep what the caller passed; R14 is free after the save. */
static void os_emit_prologue(systemz_emit_t *emit)
{
    const os_save_area_t *area = os_save_area(emit->desc);
    bool wide = emit->desc->has_64bit_gprs;
    const char *load = wide ? "LG" : "L", *store = wide ? "STG" : "ST", *r13 = systemz_gpr(emit, 13), *r15 = systemz_gpr(emit, 15);
    const char *index = systemz_no_index(emit);
    systemz_op(emit, wide ? "STMG" : "STM", "%s,%s,%d(%s)", systemz_gpr(emit, 14), systemz_gpr(emit, 12), area->r14, r13);
    systemz_emit_establish_base(emit);
    systemz_op(emit, load, "%s,%d(%s%s)", r15, area->nab, index, r13);
    systemz_op(emit, store, "%s,%d(%s%s)", r13, area->back, index, r15);
    /* The 64-bit caller's forward chain is its NAB already. */
    if (!area->format_4)
        systemz_op(emit, store, "%s,%d(%s%s)", r15, area->forward, index, r13);
    else
        systemz_op(emit, "MVC", "%d(4,%s),%s", OS_F4SA_ID_OFFSET, r15, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, OS_F4SA_ID, NULL));
    systemz_op(emit, wide ? "LGR" : "LR", "%s,%s", r13, r15);
    if (systemz_short_displacement(emit->frame_size)) {
        systemz_load_address(emit, r15, emit->frame_size, NULL, r15);
    } else {
        systemz_emit_load_imm(emit, 14, emit->frame_size);
        systemz_op(emit, wide ? "AGR" : "AR", "%s,%s", r15, systemz_temp(emit, 14));
    }
    systemz_op(emit, store, "%s,%d(%s%s)", r15, area->nab, index, r13);
    os_save_fprs(emit, "STD");
}

static void os_emit_epilogue(systemz_emit_t *emit)
{
    const os_save_area_t *area = os_save_area(emit->desc);
    os_save_fprs(emit, "LD");
    systemz_mvs_emit_return(emit, area->back, area->r14, area->r0);
}

/* An argument value at byte imm of the list R1 addresses on entry. */
static void os_emit_incoming_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    (void)index;
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, instr.def);
    if (!info || !instr.has_imm || instr.imm < 0 || instr.imm > INT32_MAX) {
        emit->code.failed = true;
        return;
    }
    char operand[SYSTEMZ_OPERAND_CAP];
    const char *list = systemz_gpr(emit, emit->desc->param_list_reg);
    bool fits = systemz_short_displacement(instr.imm);
    if (fits) {
        snprintf(operand, sizeof(operand), "%lld(%s%s)", (long long)instr.imm, systemz_no_index(emit), list);
    } else {
        systemz_emit_load_imm(emit, 14, instr.imm);
        snprintf(operand, sizeof(operand), "0(%s,%s)", systemz_temp(emit, 14), list);
    }
    systemz_emit_narrow_load_prefix(emit, info, instr.def);
    systemz_op(emit, systemz_load_op(emit, info->size_bits, info->reg_class, false), "%s,%s", systemz_vreg_reg_name(emit, instr.def), operand);
    systemz_emit_narrow_load_suffix(emit, info, instr.def);
}

/* An argument value at byte imm of the outgoing area. */
static void os_emit_call_stack_arg(systemz_emit_t *emit, anvil_mir_instr_info_t instr, size_t index)
{
    anvil_mir_vreg_t value = anvil_mir_get_instr_use(emit->mir, index, 0);
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(emit->mir, value);
    int64_t offset = instr.has_imm ? (int64_t)emit->outgoing_values_offset + instr.imm : -1;
    if (!info || instr.imm < 0 || offset > INT32_MAX) {
        emit->code.failed = true;
        return;
    }
    char operand[SYSTEMZ_OPERAND_CAP];
    const char *mem = systemz_frame_operand(emit, (int)offset, 14, operand, sizeof(operand));
    systemz_op(emit, systemz_store_op(emit, info->size_bits, info->reg_class, false), "%s,%s", systemz_vreg_reg_name(emit, value), mem);
}

/* Storage at the NAB, which moves past it (rounded up to the stack's
 * alignment): the frame's callees take theirs beyond. */
static void os_emit_dynamic_alloca(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t count)
{
    const os_save_area_t *area = os_save_area(emit->desc);
    const char *dst = systemz_vreg_reg_name(emit, instr.def), *src = systemz_vreg_reg_name(emit, count);
    const char *r0 = systemz_temp(emit, 0), *r1 = systemz_temp(emit, 1), *r13 = systemz_gpr(emit, 13), *index = systemz_no_index(emit);
    long long elem_size = (long long)instr.imm;
    unsigned align_mask = emit->desc->stack_alignment - 1;
    if (emit->desc->has_64bit_gprs) {
        systemz_op(emit, "LGR", "%s,%s", r1, src);
        systemz_emit_scaled_count(emit, r1, elem_size);
        systemz_op(emit, "AGHI", "%s,%u", r1, align_mask);
        systemz_op(emit, "NILL", "%s,%u", r1, UINT16_MAX & ~align_mask);
        systemz_op(emit, "LG", "%s,%d(%s%s)", dst, area->nab, index, r13);
        systemz_op(emit, "AGR", "%s,%s", r1, dst);
        systemz_op(emit, "STG", "%s,%d(%s%s)", r1, area->nab, index, r13);
        return;
    }
    systemz_op(emit, "LR", "%s,%s", r1, src);
    if (elem_size != 1)
        systemz_op(emit, "M", "%s,%s", r0, systemz_literal(emit, SYSTEMZ_LITERAL_INTEGER, 4, elem_size, NULL));
    systemz_load_address(emit, r1, align_mask, NULL, r1);
    systemz_op(emit, "N", "%s,%s", r1, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, (int64_t)(UINT32_MAX & ~align_mask), NULL));
    systemz_op(emit, "L", "%s,%d(%s%s)", dst, area->nab, index, r13);
    systemz_op(emit, "AR", "%s,%s", r1, dst);
    systemz_op(emit, "ST", "%s,%d(%s%s)", r1, area->nab, index, r13);
}

/* The NAB copied out, or set back. */
static void os_emit_stack_extent(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t extent)
{
    const os_save_area_t *area = os_save_area(emit->desc);
    bool wide = emit->desc->has_64bit_gprs, save = instr.op == ANVIL_MIR_OP_STACK_SAVE;
    systemz_op(emit, save ? (wide ? "LG" : "L") : (wide ? "STG" : "ST"), "%s,%d(%s%s)", systemz_vreg_reg_name(emit, extent), area->nab,
               systemz_no_index(emit), systemz_gpr(emit, 13));
}

/* va_list is a cursor over the value list, as os_lower_call places the
 * values. */
static anvil_value_t *os_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    if (!desc)
        return NULL;
    anvil_va_cursor_rules_t rules = {.slot = desc->ptr_size, .right_justify = true};
    return anvil_va_cursor_arg(be->ctx, &rules, storage, type, "MVS OS linkage", name);
}

static anvil_value_t *os_build_va_copy(anvil_backend_t *be, anvil_value_t *cursor, const char *name)
{
    return anvil_va_cursor_copy(be->ctx, cursor, "MVS OS linkage", name);
}

static bool os_build_va_copy_into(anvil_backend_t *be, anvil_value_t *destination, anvil_value_t *cursor)
{
    return anvil_va_cursor_copy_into(be->ctx, destination, cursor, "MVS OS linkage");
}

#define OS_LINKAGE                                                           \
    .abi = ANVIL_ABI_MVS_OS,                                                 \
    .cc = ANVIL_CC_MVS_OS,                                                   \
    .reference_cc = ANVIL_CC_MVS_OS_REF,                                     \
    .stack_arg_align = 1,                                                    \
    .parameter_list = false,                                                 \
    .incoming_args_reloadable = false,                                       \
    .dynamic_frame_reg = -1,                                                 \
    .realign_entry_reg = -1,                                                 \
    .call_fpr_clobbers = SYSTEMZ_CALL_FPR_CLOBBERS,                          \
    .call_vector_clobbers = SYSTEMZ_CALL_VECTOR_CLOBBERS,                    \
    .call_vector_partial = SYSTEMZ_CALL_VECTOR_PARTIAL,                      \
    .saves_every_gpr = true,                                                 \
    .sret_returns_address = true,                                            \
    .sibling_calls = false,                                                  \
    .mem_routines = true,                                                    \
    .lower_params = os_lower_params,                                         \
    .lower_call = os_lower_call,                                             \
    .lower_return = systemz_mvs_lower_return,                                \
    .lower_va_start = systemz_mvs_lower_va_start,                            \
    .prepare_frame = os_prepare_frame,                                       \
    .emit_prologue = os_emit_prologue,                                       \
    .emit_epilogue = os_emit_epilogue,                                       \
    .emit_incoming_arg = os_emit_incoming_arg,                               \
    .emit_call_stack_arg = os_emit_call_stack_arg,                           \
    .emit_call = systemz_mvs_emit_call,                                      \
    .emit_dynamic_alloca = os_emit_dynamic_alloca,                           \
    .emit_stack_extent = os_emit_stack_extent,                               \
    .build_va_arg = os_build_va_arg,                                         \
    .build_va_copy = os_build_va_copy,                                       \
    .build_va_copy_into = os_build_va_copy_into,                             \
    .runtime_helpers = &anvil_libgcc_helpers

const systemz_abi_ops_t systemz_mvs_os_31_abi_ops = {
    .name = "MVS OS linkage 31",
    OS_LINKAGE,
    .pair_low_gpr = 0,
};

const systemz_abi_ops_t systemz_mvs_os_64_abi_ops = {
    .name = "MVS OS linkage 64 (F4SA)",
    OS_LINKAGE,
    .pair_low_gpr = -1,
};
