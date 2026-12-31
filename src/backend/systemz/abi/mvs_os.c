/* The standard OS linkage of MVS and z/OS (doc/MAINFRAME.md, "The OS
 * linkage of MVS and z/OS"), printed for HLASM or Assembler XF.  Metal C
 * calls and is called through it in AMODE 64 for integer and pointer
 * arguments and results alone: it returns a float, a double or an
 * aggregate in a buffer whose address is the first parameter, and in
 * AMODE 31 keeps the NAB at 8.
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
 * A frame slot aligned beyond the NAB's 8 bytes (up to a page) starts the
 * frame at the NAB rounded up to its alignment: R13 still bases the whole
 * frame, and under 64 bits the caller's forward chain (its NAB) then lies
 * below the save area, which the back chain names.
 *
 * Parameter lists (ANVIL_CC_MVS_OS): R1 addresses the arguments' values,
 * each in slots of a pointer's width (an integer narrower than a slot
 * extended to it; a float or a narrower aggregate at the slot's end; a
 * double and a word pair in two slots under 31 bits; an aggregate by value
 * in as many slots as it fills), as GCCMVS, JCC and Metal C pass them.
 * Under ANVIL_CC_MVS_OS_REF R1 addresses a list of addresses, the last
 * with its high-order bit set under 24 and 31 bits, as the CALL macro's
 * VL, COBOL and PL/I pass them: a pointer argument is its entry (the
 * storage it addresses passed by reference), another argument's entry the
 * address of a copy made for the call (by content); such a function takes
 * no variable arguments.  An aggregate result goes to the storage whose
 * address the caller passes in R0, which the callee also returns in R15. */

#include "../systemz_internal.h"
#include "../../common/va_cursor.h"

/* The F4SA: R14-R12 from byte 8, the back chain at 128, the forward chain
 * (the NAB, as Metal C keeps it) at 136. */
static const systemz_save_area_t os_f4sa = {SYSTEMZ_F4SA_BACK_CHAIN, SYSTEMZ_OS_NAB_64, 8, 24, SYSTEMZ_OS_NAB_64, true};

/* The 72-byte save area of 24- and 31-bit code, with the NAB at 76 where
 * GCCMVS, PDPCLIB and LE keep it. */
static const systemz_save_area_t os_save_area_72 = SYSTEMZ_SAVE_AREA_72(SYSTEMZ_OS_NAB_31);

/* R0 carries the address of an aggregate result's storage into the call. */
enum { OS_RESULT_ADDRESS_REG = 0 };

/* C'F4SA' in EBCDIC, at byte 4 of the F4SA. */
#define OS_F4SA_ID UINT32_C(0xC6F4E2C1)
enum { OS_F4SA_ID_OFFSET = 4 };

static bool os_reference(const systemz_lower_t *lower, anvil_cc_t cc)
{
    return cc == lower->desc->abi_ops->reference_cc;
}

/* `value` with the end-of-list bit set, or cleared. */
static anvil_mir_vreg_t os_list_bit(systemz_lower_t *lower, anvil_mir_vreg_t value, bool set)
{
    anvil_mir_func_t *mir = lower->base.mir;
    anvil_mir_vreg_t mask = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t result = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, false);
    anvil_mir_vreg_t uses[] = {value, mask};
    int64_t bits = set ? (int64_t)SYSTEMZ_LIST_END : (int64_t)(SYSTEMZ_LIST_END - 1);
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

/* A parameter under ANVIL_CC_MVS_OS_REF: its list entry is its address, or
 * itself for a pointer. */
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
    if (attr == ANVIL_PARAM_BYVAL || param->type->kind == ANVIL_TYPE_PTR)
        return anvil_lower_vreg_put(&lower->base.values, param, address);
    if (systemz_needs_pair(lower, param->type)) {
        /* The high word first, the low word one word on. */
        anvil_wide_pair_t pair;
        anvil_mir_vreg_t uses[] = {address};
        return anvil_wide_new(mir, systemz_type_is_u64(param->type), &pair) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_LOAD, pair.hi, uses, 1) &&
               anvil_mir_add_instr_imm_uses(mir, ANVIL_MIR_OP_LOAD, pair.lo, uses, 1, (int64_t)desc->ptr_size) &&
               anvil_lower_wide_put(&lower->base.pairs, param, pair);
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
    if (needs_list && (list = systemz_entry_register(lower, desc->param_list_reg)) == ANVIL_MIR_NO_VREG)
        return false;

    int64_t offset = 0;
    for (size_t i = 0; i < func->num_params; i++) {
        anvil_value_t *param = func->params[i];
        anvil_param_attr_t attr = anvil_type_func_param_attr(func->type, i);
        if (attr == ANVIL_PARAM_SRET) {
            /* The result's storage arrives in R0. */
            anvil_mir_vreg_t pointer = systemz_entry_register(lower, OS_RESULT_ADDRESS_REG);
            if (pointer == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, pointer))
                return false;
            lower->sret_pointer = pointer;
            continue;
        }
        if (param->type->kind == ANVIL_TYPE_VECTOR)
            return os_fail(lower, "the OS linkage passes no vector argument");
        if (reference) {
            if (!os_reference_param(lower, param, attr, offset))
                return false;
            offset += slot;
            continue;
        }
        if (attr == ANVIL_PARAM_BYVAL) {
            anvil_type_t *object = param->type->data.pointee;
            int64_t skip = object->size < slot ? (int64_t)(slot - object->size) : 0;
            anvil_mir_vreg_t address = systemz_offset_address(lower, list, offset + skip);
            if (address == ANVIL_MIR_NO_VREG || !anvil_lower_vreg_put(&lower->base.values, param, address))
                return false;
            offset += anvil_align_int64((int64_t)object->size, slot);
            continue;
        }
        if (systemz_needs_pair(lower, param->type)) {
            anvil_wide_pair_t pair;
            if (!anvil_wide_new(mir, systemz_type_is_u64(param->type), &pair) ||
                !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, pair.hi, offset) ||
                !anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, pair.lo, offset + slot) || !anvil_lower_wide_put(&lower->base.pairs, param, pair))
                return false;
            offset += 2 * slot;
            continue;
        }
        anvil_mir_vreg_t value = systemz_add_vreg_for_type(lower, param->type);
        const anvil_mir_vreg_info_t *info = value != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, value) : NULL;
        if (!info)
            return false;
        int64_t bytes = anvil_mir_size_bytes(info->size_bits);
        int64_t skip = bytes < (int64_t)slot ? (int64_t)slot - bytes : 0;
        if (!anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_INCOMING_STACK_ARG, value, offset + skip) || !anvil_lower_vreg_put(&lower->base.values, param, value))
            return false;
        offset += anvil_align_int64(bytes, slot);
    }
    lower->base.incoming_stack_bytes = offset;
    if (variadic && (lower->va_base = systemz_offset_address(lower, list, offset)) == ANVIL_MIR_NO_VREG)
        return false;
    return true;
}

typedef struct {
    anvil_ctx_t *ctx;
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
        anvil_mir_vreg_t *values = anvil_ctx_realloc(args->ctx, args->values, capacity * sizeof(*values));
        if (!values)
            return false;
        args->values = values;
        int64_t *offsets = anvil_ctx_realloc(args->ctx, args->offsets, capacity * sizeof(*offsets));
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

/* An address list's entry: a pointer argument itself, or the address of a
 * copy of the argument made for the call. */
static anvil_mir_vreg_t os_reference_entry(systemz_lower_t *lower, anvil_value_t *arg, anvil_param_attr_t attr, anvil_mir_vreg_t value)
{
    anvil_mir_func_t *mir = lower->base.mir;
    anvil_agg_target_t target = systemz_agg_target(lower->desc);
    unsigned word = lower->desc->ptr_size;
    if (attr != ANVIL_PARAM_BYVAL && arg->type->kind == ANVIL_TYPE_PTR)
        return value;
    if (attr == ANVIL_PARAM_BYVAL) {
        anvil_type_t *object = arg->type->data.pointee;
        anvil_mir_vreg_t copy = anvil_agg_frame_object(mir, object->size, object->align, target);
        return copy != ANVIL_MIR_NO_VREG && anvil_agg_copy(mir, value, copy, object->size, target) ? copy : ANVIL_MIR_NO_VREG;
    }
    if (systemz_needs_pair(lower, arg->type)) {
        anvil_wide_pair_t pair;
        anvil_mir_vreg_t copy = anvil_agg_frame_object(mir, 2 * word, 2 * word, target);
        return copy != ANVIL_MIR_NO_VREG && anvil_ir_value_pair(&lower->base, arg, &pair) && anvil_agg_store(mir, pair.hi, copy, 0) &&
                       anvil_agg_store(mir, pair.lo, copy, (int64_t)word)
                   ? copy
                   : ANVIL_MIR_NO_VREG;
    }
    anvil_mir_vreg_t copy = anvil_agg_frame_object(mir, arg->type->size ? arg->type->size : word, arg->type->align ? arg->type->align : word, target);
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
    if (instr->result && instr->result->type->kind == ANVIL_TYPE_VECTOR)
        return os_fail(lower, "the OS linkage returns no vector");
    bool reference = os_reference(lower, instr->call_cc);
    os_args_t args = {.ctx = lower->base.func->parent ? lower->base.func->parent->ctx : NULL};
    anvil_mir_vreg_t result_storage = ANVIL_MIR_NO_VREG;
    int64_t offset = 0;
    bool ok = true;
    /* Every value first: materializing one may append MIR, a call's
     * included. */
    for (size_t i = 0; ok && i + 1 < instr->num_operands; i++) {
        anvil_value_t *arg = instr->operands[i + 1];
        anvil_param_attr_t attr = anvil_call_arg_attr(instr, fn_type, i);
        if (arg->type->kind == ANVIL_TYPE_VECTOR) {
            ok = os_fail(lower, "the OS linkage passes no vector argument");
            break;
        }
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
            ok = os_add_arg(&args, os_reference_entry(lower, arg, attr, value), offset);
            offset += slot;
            continue;
        }
        if (attr == ANVIL_PARAM_BYVAL) {
            size_t size = arg->type->data.pointee->size;
            ok = os_aggregate_arg(lower, &args, value, size, offset);
            offset += anvil_align_int64((int64_t)size, slot);
            continue;
        }
        if (pair) {
            anvil_wide_pair_t words;
            ok = anvil_ir_value_pair(&lower->base, arg, &words) && os_add_arg(&args, words.hi, offset) && os_add_arg(&args, words.lo, offset + slot);
            offset += 2 * slot;
            continue;
        }
        if (!systemz_type_is_fp(arg->type))
            value = systemz_widen_to_register(lower, value, arg->type);
        const anvil_mir_vreg_info_t *info = value != ANVIL_MIR_NO_VREG ? anvil_mir_get_vreg_info(mir, value) : NULL;
        ok = info != NULL;
        if (!ok)
            break;
        int64_t bytes = anvil_mir_size_bytes(info->size_bits);
        ok = os_add_arg(&args, value, offset + (bytes < (int64_t)slot ? (int64_t)slot - bytes : 0));
        offset += anvil_align_int64(bytes, slot);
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
        ok = hidden != ANVIL_MIR_NO_VREG && anvil_mir_set_fixed_reg(mir, hidden, OS_RESULT_ADDRESS_REG) && anvil_mir_add_instr(mir, ANVIL_MIR_OP_COPY, hidden, uses, 1);
    }
    return ok && systemz_lower_call_result(lower, instr, callee, hidden);
}

static bool os_lower_return(systemz_lower_t *lower, anvil_value_t *value)
{
    if (value && value->type->kind == ANVIL_TYPE_VECTOR)
        return os_fail(lower, "the OS linkage returns no vector");
    return systemz_mvs_lower_return(lower, value);
}

/* The frame from R13: the save area, the NAB word and the image
 * temporary (the descriptor's fp_temp_offset), the outgoing argument values
 * from local_area_offset (R1 addresses them for a call), the frame slots
 * and spills, the saved FPRs.  A frame that realigns starts at the
 * caller's NAB rounded up to the alignment (os_emit_prologue): R13 bases
 * every part of it, so no register leaves the pool. */
static bool os_prepare_frame(systemz_emit_t *emit)
{
    const anvil_mir_func_t *mir = emit->mir;
    const anvil_mainframe_target_desc_t *desc = emit->desc;
    emit->frame_reg = desc->save_area_reg;
    emit->entry_reg = -1;
    emit->realign = anvil_mir_frame_realignment(mir, 1);
    emit->image_temp_offset = (int)desc->fp_temp_offset;
    int outgoing = 0, start = 0, end = 0;
    size_t num_frame, num_spills, num_instrs = anvil_mir_num_instrs(mir);
    uint32_t align = emit->realign ? emit->realign : desc->stack_alignment;
    anvil_mir_slot_rules_t rules = {1, align, 0, desc->stack_alignment, false, 0, 0};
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

    return systemz_layout_saved_fprs(emit, &end) && anvil_add_align_int(end, 0, (int)desc->stack_alignment, &emit->frame_size);
}

/* R14-R12 into the caller's save area, the literal pool's base from R15,
 * then the frame at the caller's NAB (rounded up to the frame's alignment
 * where it realigns) chained both ways and the NAB past it.  R0 and R1
 * keep what the caller passed; R14 is free after the save. */
static void os_emit_prologue(systemz_emit_t *emit)
{
    const systemz_save_area_t *area = emit->desc->abi_ops->save_area;
    bool wide = emit->desc->has_64bit_gprs;
    const char *load = wide ? "LG" : "L", *store = wide ? "STG" : "ST", *r13 = systemz_gpr(emit, 13), *r15 = systemz_gpr(emit, 15);
    const char *index = systemz_no_index(emit);
    systemz_op(emit, wide ? "STMG" : "STM", "%s,%s,%d(%s)", systemz_gpr(emit, 14), systemz_gpr(emit, 12), area->r14, r13);
    systemz_emit_establish_base(emit);
    systemz_op(emit, load, "%s,%d(%s%s)", r15, area->nab, index, r13);
    if (emit->realign)
        systemz_emit_round_up(emit, r15, emit->realign - 1);
    /* The 64-bit caller's forward chain is its NAB, which a realigned
     * frame's save area lies above; the back chain links it. */
    if (!area->format_4) {
        systemz_mvs_emit_chain(emit, 13, 15, true);
    } else {
        systemz_op(emit, store, "%s,%d(%s%s)", r13, area->back, index, r15);
        systemz_op(emit, "MVC", "%d(4,%s),%s", OS_F4SA_ID_OFFSET, r15, systemz_literal(emit, SYSTEMZ_LITERAL_BITS, 4, OS_F4SA_ID, NULL));
    }
    systemz_op(emit, wide ? "LGR" : "LR", "%s,%s", r13, r15);
    if (systemz_short_displacement(emit->frame_size)) {
        systemz_load_address(emit, r15, emit->frame_size, NULL, r15);
    } else {
        systemz_emit_load_imm(emit, 14, emit->frame_size);
        systemz_op(emit, wide ? "AGR" : "AR", "%s,%s", r15, systemz_temp(emit, 14));
    }
    systemz_op(emit, store, "%s,%d(%s%s)", r15, area->nab, index, r13);
    systemz_emit_saved_fprs(emit, "STD", 14, 0);
}

static void os_emit_epilogue(systemz_emit_t *emit)
{
    systemz_emit_saved_fprs(emit, "LD", 14, 0);
    systemz_mvs_emit_return(emit);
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
    int64_t offset = (int64_t)emit->outgoing_values_offset + instr.imm;
    if (!info || !instr.has_imm || instr.imm < 0 || offset > INT32_MAX) {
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
    const systemz_save_area_t *area = emit->desc->abi_ops->save_area;
    const char *dst = systemz_vreg_reg_name(emit, instr.def), *src = systemz_vreg_reg_name(emit, count);
    const char *r1 = systemz_temp(emit, 1), *r13 = systemz_gpr(emit, 13), *index = systemz_no_index(emit);
    long long elem_size = (long long)instr.imm;
    unsigned align_mask = emit->desc->stack_alignment - 1;
    bool wide = emit->desc->has_64bit_gprs;
    systemz_op(emit, wide ? "LGR" : "LR", "%s,%s", r1, src);
    systemz_emit_scaled_count(emit, 1, elem_size);
    systemz_emit_round_up(emit, r1, align_mask);
    systemz_op(emit, wide ? "LG" : "L", "%s,%d(%s%s)", dst, area->nab, index, r13);
    systemz_op(emit, wide ? "AGR" : "AR", "%s,%s", r1, dst);
    systemz_op(emit, wide ? "STG" : "ST", "%s,%d(%s%s)", r1, area->nab, index, r13);
}

/* The NAB copied out, or set back. */
static void os_emit_stack_extent(systemz_emit_t *emit, anvil_mir_instr_info_t instr, anvil_mir_vreg_t extent)
{
    const systemz_save_area_t *area = emit->desc->abi_ops->save_area;
    bool wide = emit->desc->has_64bit_gprs, save = instr.op == ANVIL_MIR_OP_STACK_SAVE;
    systemz_op(emit, save ? (wide ? "LG" : "L") : (wide ? "STG" : "ST"), "%s,%d(%s%s)", systemz_vreg_reg_name(emit, extent), area->nab,
               systemz_no_index(emit), systemz_gpr(emit, 13));
}

/* va_list is a cursor over the value list, as os_lower_call places the
 * values; va_copy copies it, as under the arena. */
static anvil_value_t *os_build_va_arg(anvil_backend_t *be, anvil_value_t *storage, anvil_type_t *type, const char *name)
{
    const anvil_mainframe_target_desc_t *desc = systemz_backend_desc(be);
    if (!desc)
        return NULL;
    anvil_va_cursor_rules_t rules = {.slot = desc->ptr_size, .right_justify = true};
    return anvil_va_cursor_arg(be->ctx, &rules, storage, type, "MVS OS linkage", name);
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
    .defined_return_code = true,                                             \
    .sibling_calls = false,                                                  \
    .mem_routines = false,                                                   \
    .lower_params = os_lower_params,                                         \
    .lower_call = os_lower_call,                                             \
    .lower_return = os_lower_return,                                         \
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
    .build_va_copy = systemz_mvs_build_va_copy,                              \
    .build_va_copy_into = systemz_mvs_build_va_copy_into,                    \
    .runtime_helpers = &anvil_libgcc_helpers,                                \
    .gccmvs_names = true

const systemz_abi_ops_t systemz_mvs_os_31_abi_ops = {
    .name = "MVS OS linkage 31",
    OS_LINKAGE,
    .pair_low_gpr = 0,
    .save_area = &os_save_area_72,
};

const systemz_abi_ops_t systemz_mvs_os_64_abi_ops = {
    .name = "MVS OS linkage 64 (F4SA)",
    OS_LINKAGE,
    .pair_low_gpr = -1,
    .save_area = &os_f4sa,
};
