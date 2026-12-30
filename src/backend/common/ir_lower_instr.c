/* The IR-to-MachineIR lowering every back end shares (ir_lower.h): the
 * function driver and the instructions whose MIR form does not depend on
 * the target, which leaves its calls, returns, VA_START and atomics to its
 * target_instr hook. */
#include "ir_lower.h"
#include "narrow_mir.h"

#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"

bool anvil_ir_low_bit(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, anvil_mir_vreg_t def)
{
    anvil_mir_vreg_t one = anvil_ir_bool_vreg(lower);
    anvil_mir_vreg_t uses[] = {value, one};
    return value != ANVIL_MIR_NO_VREG && def != ANVIL_MIR_NO_VREG && one != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(lower->mir, ANVIL_MIR_OP_MOV, one, 1) &&
           anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_AND, def, uses, 2);
}

/* A shift's or rotate's count: one held in a word pair counts by its low
 * word (a shift's count is below the width it shifts; a rotate's counts
 * modulo that width, a power of two that divides 2^32). */
static anvil_mir_vreg_t lower_count(anvil_ir_lower_t *lower, anvil_value_t *count)
{
    return anvil_ir_is_pair(lower, count->type) ? anvil_ir_address_word(lower, count, false) : anvil_ir_lower_value(lower, count);
}

static bool lower_vector(anvil_ir_lower_t *lower, const anvil_instr_t *instr, const anvil_vector_mir_form_t *form)
{
    anvil_mir_vreg_t uses[ANVIL_VECTOR_MAX_USES] = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG};
    bool counted = anvil_op_has(instr->op, ANVIL_OPF_COUNT);
    for (size_t operand = 0; operand < form->num_uses; operand++) {
        anvil_value_t *value = instr->operands[operand];
        uses[operand] = counted && operand == 1 ? lower_count(lower, value) : anvil_ir_lower_value(lower, value);
    }
    anvil_mir_vreg_t def = form->supported ? lower->vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
    return anvil_vector_mir_emit(lower->mir, form, def, uses) && anvil_lower_vreg_put(&lower->values, instr->result, def);
}

static bool lower_binary(anvil_ir_lower_t *lower, const anvil_instr_t *instr, anvil_mir_opcode_t mir_op)
{
    anvil_mir_vreg_t lhs = anvil_ir_lower_value(lower, instr->operands[0]);
    /* Of an operation on one register, a second operand in a word pair is
     * a shift count. */
    anvil_mir_vreg_t rhs = lower_count(lower, instr->operands[1]);
    anvil_mir_vreg_t def = instr->result ? lower->vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
    if (lhs == ANVIL_MIR_NO_VREG || rhs == ANVIL_MIR_NO_VREG || def == ANVIL_MIR_NO_VREG)
        return false;
    if (!anvil_mir_op_is_any_compare(mir_op) && !anvil_ir_match_operand_sizes(lower, &lhs, &rhs, def))
        return false;
    anvil_mir_vreg_t uses[] = {lhs, rhs};
    bool added;
    if (mir_op == ANVIL_MIR_OP_FCMP)
        added = anvil_mir_add_instr_imm_uses(lower->mir, mir_op, def, uses, 2, instr->fcmp_pred);
    else if (lower->narrowest_operation_bits)
        added = anvil_mir_add_binary_extending(lower->mir, mir_op, def, lhs, rhs, (uint16_t)lower->narrowest_operation_bits);
    else
        added = anvil_mir_add_instr(lower->mir, mir_op, def, uses, 2);
    return added && anvil_lower_vreg_put(&lower->values, instr->result, def);
}

static bool lower_unary(anvil_ir_lower_t *lower, const anvil_instr_t *instr, anvil_mir_opcode_t mir_op)
{
    anvil_mir_vreg_t value = anvil_ir_lower_value(lower, instr->operands[0]);
    anvil_mir_vreg_t def = instr->result ? lower->vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t uses[] = {value};
    return value != ANVIL_MIR_NO_VREG && def != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(lower->mir, mir_op, def, uses, 1) &&
           anvil_lower_vreg_put(&lower->values, instr->result, def);
}

/* A conversion to i1: the low bit of the integer value (of the integer an
 * FP value converts to unsigned). */
static bool cast_to_bool(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, anvil_mir_opcode_t mir_op, anvil_mir_vreg_t def)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->mir, value);
    if (info && info->reg_class == ANVIL_MIR_REG_FPR) {
        anvil_mir_vreg_t converted = anvil_mir_add_vreg_typed(lower->mir, ANVIL_MIR_REG_GPR, 32, false);
        anvil_mir_vreg_t uses[] = {value};
        if (mir_op != ANVIL_MIR_OP_FPTOUI || converted == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr(lower->mir, mir_op, converted, uses, 1))
            return false;
        value = converted;
        info = anvil_mir_get_vreg_info(lower->mir, value);
    }
    if (!info || info->reg_class != ANVIL_MIR_REG_GPR)
        return false;
    if (info->size_bits > 8) {
        anvil_mir_vreg_t narrowed = anvil_ir_bool_vreg(lower);
        anvil_mir_vreg_t uses[] = {value};
        if (narrowed == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_TRUNC, narrowed, uses, 1))
            return false;
        value = narrowed;
    }
    return anvil_ir_low_bit(lower, value, def);
}

static bool lower_cast(anvil_ir_lower_t *lower, const anvil_instr_t *instr, anvil_mir_opcode_t mir_op)
{
    if (!instr->result)
        return false;
    /* A pointer reinterpreted as another pointer is the same value (a
     * constant offset from a base stays one, for the accesses to fold). */
    if (anvil_cast_keeps_value(instr)) {
        anvil_mir_vreg_t base = ANVIL_MIR_NO_VREG;
        int64_t offset = 0;
        if (anvil_lower_address_get(&lower->addresses, instr->operands[0], &base, &offset))
            return anvil_lower_address_put(&lower->addresses, instr->result, base, offset);
        anvil_mir_vreg_t same = anvil_ir_lower_value(lower, instr->operands[0]);
        return same != ANVIL_MIR_NO_VREG && anvil_lower_vreg_put(&lower->values, instr->result, same);
    }
    anvil_mir_vreg_t value = anvil_ir_lower_value(lower, instr->operands[0]);
    anvil_mir_vreg_t def = lower->vreg_for_type(lower, instr->result->type);
    if (value == ANVIL_MIR_NO_VREG || def == ANVIL_MIR_NO_VREG)
        return false;
    /* Narrow integers convert from their extended value. */
    value = anvil_mir_int_to_fp_source(lower->mir, mir_op, value, 32);
    if (value == ANVIL_MIR_NO_VREG)
        return false;
    if (instr->result->type->kind == ANVIL_TYPE_I1 && instr->operands[0]->type->kind != ANVIL_TYPE_I1)
        return cast_to_bool(lower, value, mir_op, def) && anvil_lower_vreg_put(&lower->values, instr->result, def);
    if (mir_op == ANVIL_MIR_OP_BITCAST) {
        /* A pointer and an integer of another width: a truncation or a
         * zero extension. */
        const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(lower->mir, value);
        const anvil_mir_vreg_info_t *to = anvil_mir_get_vreg_info(lower->mir, def);
        if (!from || !to)
            return false;
        if (from->size_bits != to->size_bits) {
            if (instr->op != ANVIL_OP_PTRTOINT && instr->op != ANVIL_OP_INTTOPTR)
                return false;
            mir_op = from->size_bits < to->size_bits ? ANVIL_MIR_OP_ZEXT : ANVIL_MIR_OP_TRUNC;
        }
    }
    anvil_mir_vreg_t uses[] = {value};
    /* A boolean lives as a byte holding 0 or 1: its zero extension to a
     * byte is a copy, its sign extension its zero extension negated. */
    if ((mir_op == ANVIL_MIR_OP_ZEXT || mir_op == ANVIL_MIR_OP_SEXT) && instr->operands[0]->type->kind == ANVIL_TYPE_I1) {
        const anvil_mir_vreg_info_t *from = anvil_mir_get_vreg_info(lower->mir, value), *to = anvil_mir_get_vreg_info(lower->mir, def);
        if (!from || !to)
            return false;
        anvil_mir_opcode_t widen = from->size_bits < to->size_bits ? ANVIL_MIR_OP_ZEXT : ANVIL_MIR_OP_COPY;
        anvil_mir_vreg_t extended = mir_op == ANVIL_MIR_OP_ZEXT ? def : lower->vreg_for_type(lower, instr->result->type);
        anvil_mir_vreg_t negated[] = {extended};
        return extended != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(lower->mir, widen, extended, uses, 1) &&
               (mir_op == ANVIL_MIR_OP_ZEXT || anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_NEG, def, negated, 1)) &&
               anvil_lower_vreg_put(&lower->values, instr->result, def);
    }
    return anvil_mir_add_instr(lower->mir, mir_op, def, uses, 1) && anvil_lower_vreg_put(&lower->values, instr->result, def);
}

/* A byte-reversed access: the last instruction added. */
static bool reverse_access(anvil_ir_lower_t *lower)
{
    return anvil_mir_set_instr_byte_reversed(lower->mir, anvil_mir_num_instrs(lower->mir) - 1, true);
}

/* An i1 is loaded and stored as a byte holding 0 or 1.  A load whose BSWAP
 * folds into it gives that BSWAP's result. */
static bool lower_load(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_vreg_t base;
    int64_t displacement;
    if (!instr->result || !anvil_ir_lower_memory_address(lower, instr->operands[0], instr->result->type->size, &base, &displacement))
        return false;
    anvil_mir_vreg_t def = lower->vreg_for_type(lower, instr->result->type);
    if (def == ANVIL_MIR_NO_VREG)
        return false;
    const anvil_instr_t *bswap = anvil_ir_reversed_access(lower, instr);
    if (bswap) {
        anvil_mir_vreg_t address[] = {base};
        return anvil_ir_add_access(lower, ANVIL_MIR_OP_LOAD, def, address, 1, displacement) && reverse_access(lower) &&
               anvil_lower_vreg_put(&lower->values, bswap->result, def);
    }
    /* Its sign unobserved: loaded zero-extended. */
    if (instr->sign_unobserved && !anvil_mir_set_vreg_signed(lower->mir, def, false))
        return false;
    bool is_bool = instr->result->type->kind == ANVIL_TYPE_I1;
    anvil_mir_vreg_t loaded = is_bool ? anvil_ir_bool_vreg(lower) : def;
    anvil_mir_vreg_t uses[] = {base};
    return loaded != ANVIL_MIR_NO_VREG && anvil_ir_add_access(lower, ANVIL_MIR_OP_LOAD, loaded, uses, 1, displacement) &&
           (!is_bool || anvil_ir_low_bit(lower, loaded, def)) && anvil_lower_vreg_put(&lower->values, instr->result, def);
}

static bool lower_store(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    const anvil_instr_t *bswap = anvil_ir_reversed_access(lower, instr);
    anvil_mir_vreg_t value = anvil_ir_lower_value(lower, bswap ? bswap->operands[0] : instr->operands[0]);
    anvil_mir_vreg_t base;
    int64_t displacement;
    if (value == ANVIL_MIR_NO_VREG || !anvil_ir_lower_memory_address(lower, instr->operands[1], instr->operands[0]->type->size, &base, &displacement))
        return false;
    if (instr->operands[0]->type->kind == ANVIL_TYPE_I1) {
        anvil_mir_vreg_t bit = anvil_ir_bool_vreg(lower);
        if (!anvil_ir_low_bit(lower, value, bit))
            return false;
        value = bit;
    }
    anvil_mir_vreg_t uses[] = {value, base};
    return anvil_ir_add_access(lower, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, uses, 2, displacement) && (!bswap || reverse_access(lower));
}

/* A masked vector access (MIR VECTOR of MASKED_LOAD or MASKED_STORE): the
 * address, then the control, a count (in the low word of a word pair) or a
 * lane mask; legal where the target prices the shape the control gives
 * (UNIFORM for a count, LANES for a mask). */
static bool lower_masked_access(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    bool store = instr->op == ANVIL_OP_MASKED_STORE;
    if (instr->num_operands != (store ? 3u : 2u) || (!store && !instr->result))
        return false;
    anvil_type_t *vector = store ? instr->operands[0]->type : instr->result->type;
    anvil_value_t *control = instr->operands[store ? 2 : 1];
    bool count = control->type->kind != ANVIL_TYPE_VECTOR;
    if (vector->kind != ANVIL_TYPE_VECTOR ||
        !anvil_vector_shape_cost(lower->func->owner_ctx, instr->op, vector, count ? ANVIL_VECTOR_SHAPE_UNIFORM : ANVIL_VECTOR_SHAPE_LANES)) {
        anvil_set_error(lower->func->owner_ctx, ANVIL_ERR_CODEGEN, "The target has no masked vector access of this form");
        return false;
    }
    anvil_mir_vreg_t uses[3];
    size_t used = 0;
    if (store)
        uses[used++] = anvil_ir_lower_value(lower, instr->operands[0]);
    uses[used++] = anvil_ir_lower_value(lower, instr->operands[store ? 1 : 0]);
    uses[used++] = count && anvil_ir_is_pair(lower, control->type) ? anvil_ir_address_word(lower, control, false) : anvil_ir_lower_value(lower, control);
    anvil_mir_vreg_t def = store ? ANVIL_MIR_NO_VREG : lower->vreg_for_type(lower, vector);
    for (size_t use = 0; use < used; use++) {
        if (uses[use] == ANVIL_MIR_NO_VREG)
            return false;
    }
    return (store || def != ANVIL_MIR_NO_VREG) && anvil_mir_add_vector(lower->mir, instr->op, def, uses, used, (unsigned)vector->data.vector.element->size * 8) &&
           (store || anvil_lower_vreg_put(&lower->values, instr->result, def));
}

bool anvil_ir_lower_atomic(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    enum { ATOMIC_MAX_USES = 3 };
    anvil_mir_vreg_t uses[ATOMIC_MAX_USES];
    if (!anvil_op_is_atomic(instr->op) || instr->num_operands > ATOMIC_MAX_USES)
        return false;
    bool pair = instr->result && anvil_ir_is_pair(lower, instr->result->type);
    for (size_t operand = 0; operand < instr->num_operands; operand++)
        pair |= anvil_ir_is_pair(lower, instr->operands[operand]->type);
    if (pair) {
        if (lower->func->parent && lower->func->parent->ctx)
            anvil_set_error(lower->func->parent->ctx, ANVIL_ERR_CODEGEN, "atomics on values wider than a register are not supported on this target");
        return false;
    }
    for (size_t operand = 0; operand < instr->num_operands; operand++) {
        uses[operand] = anvil_ir_lower_value(lower, instr->operands[operand]);
        if (uses[operand] == ANVIL_MIR_NO_VREG)
            return false;
    }
    anvil_mir_vreg_t def = instr->result ? lower->vreg_for_type(lower, instr->result->type) : ANVIL_MIR_NO_VREG;
    return (!instr->result || def != ANVIL_MIR_NO_VREG) && anvil_mir_add_atomic(lower->mir, instr->op, def, uses, instr->num_operands, &instr->atomic) &&
           (!instr->result || anvil_lower_vreg_put(&lower->values, instr->result, def));
}

bool anvil_ir_lower_instr(anvil_ir_lower_t *lower, anvil_instr_t *instr)
{
    if (instr->op == ANVIL_OP_NOP || instr->op == ANVIL_OP_PHI || instr == lower->sibling_exit)
        return true;
    /* Bit counts and byte swaps of single values, in every form. */
    if (anvil_ir_bit_instr(instr))
        return anvil_ir_lower_bit_instr(lower, instr);
    if (anvil_ir_soft_float_instr(lower, instr))
        return anvil_ir_lower_soft_float(lower, instr);
    /* Vector arithmetic and broadcasts, and the scalar operations the
     * target's table prices (FMA, FSQRT), where the target has them. */
    anvil_vector_mir_form_t vector;
    if (anvil_vector_mir_form(lower->func->owner_ctx, instr, &vector))
        return lower_vector(lower, instr, &vector);
    if (anvil_ir_pair_instr(lower, instr))
        return anvil_ir_lower_pair_instr(lower, instr);
    anvil_mir_opcode_t mir_op;
    if (instr->num_operands == 2 && anvil_ir_binary_op(instr->op, &mir_op))
        return lower_binary(lower, instr, mir_op);
    if (instr->num_operands == 1 && anvil_ir_unary_op(instr->op, &mir_op))
        return lower_unary(lower, instr, mir_op);
    if (instr->num_operands == 1 && anvil_ir_cast_op(instr->op, &mir_op))
        return lower_cast(lower, instr, mir_op);
    switch (instr->op) {
    case ANVIL_OP_ALLOCA:
        return anvil_ir_lower_alloca(lower, instr);
    case ANVIL_OP_STACK_SAVE:
    case ANVIL_OP_STACK_RESTORE:
        return anvil_ir_lower_stack_extent(lower, instr);
    case ANVIL_OP_GEP:
        return anvil_ir_lower_gep(lower, instr);
    case ANVIL_OP_STRUCT_GEP:
        return anvil_ir_lower_struct_gep(lower, instr);
    case ANVIL_OP_SELECT:
        return anvil_ir_lower_select(lower, instr);
    case ANVIL_OP_LOAD:
        return instr->num_operands == 1 && lower_load(lower, instr);
    case ANVIL_OP_STORE:
        return instr->num_operands == 2 && lower_store(lower, instr);
    case ANVIL_OP_MASKED_LOAD:
    case ANVIL_OP_MASKED_STORE:
        return lower_masked_access(lower, instr);
    case ANVIL_OP_BR:
        return anvil_ir_lower_branch(lower, instr);
    case ANVIL_OP_BR_COND:
        return anvil_ir_lower_cond_branch(lower, instr);
    case ANVIL_OP_SWITCH:
        return anvil_ir_lower_switch(lower, instr);
    default:
        return lower->target_instr(lower, instr);
    }
}

/* A value passed or returned by value, or the object a BYVAL or SRET
 * pointer names, may land in a frame slot (the caller's copy or result,
 * the callee's copy of an argument its area does not align), so its
 * alignment is at most what a frame slot takes (anvil_ctx_max_stack_alignment:
 * a target whose prologue realigns places its stack arguments by words,
 * whatever their alignment): refused here with that cause rather than in
 * the printer. */
static bool value_fits_stack(const anvil_ir_lower_t *lower, const anvil_type_t *type, anvil_param_attr_t attr)
{
    if (type && attr != ANVIL_PARAM_PLAIN && type->kind == ANVIL_TYPE_PTR)
        type = type->data.pointee;
    size_t align = type ? anvil_object_alignment(type, 0) : 0;
    size_t limit = anvil_ctx_max_stack_alignment(lower->func->owner_ctx);
    if (align <= limit)
        return true;
    anvil_set_error(lower->func->owner_ctx, ANVIL_ERR_INVALID_TYPE, "A value passed or returned aligned to %zu bytes exceeds the most a stack object takes (%zu)", align,
                    limit);
    return false;
}

static bool values_fit_stack(const anvil_ir_lower_t *lower)
{
    const anvil_type_t *type = lower->func->type;
    if (type && type->kind == ANVIL_TYPE_FUNC) {
        if (!value_fits_stack(lower, type->data.func.ret, ANVIL_PARAM_PLAIN))
            return false;
        for (size_t i = 0; i < type->data.func.num_params; i++)
            if (!value_fits_stack(lower, type->data.func.params[i], anvil_type_func_param_attr(type, i)))
                return false;
    }
    for (anvil_block_t *block = lower->func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_CALL || instr->num_operands == 0)
                continue;
            if (instr->result && !value_fits_stack(lower, instr->result->type, ANVIL_PARAM_PLAIN))
                return false;
            const anvil_type_t *callee = anvil_sem_callee_func_type(instr->operands[0]);
            for (size_t i = 1; i < instr->num_operands; i++)
                if (instr->operands[i] && !value_fits_stack(lower, instr->operands[i]->type, anvil_call_arg_attr(instr, callee, i - 1)))
                    return false;
        }
    }
    return true;
}

static bool lower_memory_disjoint(const void *location, size_t bytes, const void *other, size_t other_bytes)
{
    return anvil_memory_alias(location, bytes, other, other_bytes) == ANVIL_ALIAS_NO;
}

/* The IR address an IR load or store's MIR accesses lie within, for
 * scheduling (anvil_mir_set_instr_memory_location): only when its lowering
 * from `first` on made plain accesses of its own kind and nothing else
 * touching memory or the stack (a helper call, a copy through a frame
 * slot, a decimal or atomic sequence keeps every access unlabeled). */
static bool lower_memory_location(anvil_mir_func_t *mir, size_t first, const anvil_instr_t *instr)
{
    if ((instr->op != ANVIL_OP_LOAD && instr->op != ANVIL_OP_STORE) || instr->num_operands < (instr->op == ANVIL_OP_LOAD ? 1u : 2u))
        return true;
    const anvil_value_t *address = instr->op == ANVIL_OP_LOAD ? instr->operands[0] : instr->operands[1];
    const anvil_type_t *type = instr->op == ANVIL_OP_LOAD ? (instr->result ? instr->result->type : NULL) : instr->operands[0]->type;
    anvil_mir_opcode_t kind = instr->op == ANVIL_OP_LOAD ? ANVIL_MIR_OP_LOAD : ANVIL_MIR_OP_STORE;
    if (!address || !type || !type->size)
        return true;
    size_t end = anvil_mir_num_instrs(mir);
    anvil_mir_instr_info_t info;
    for (size_t index = first; index < end; index++) {
        if (!anvil_mir_get_instr_info(mir, index, &info))
            return false;
        switch (info.op) {
        case ANVIL_MIR_OP_LOAD:
        case ANVIL_MIR_OP_STORE:
            if (info.op != kind)
                return true;
            break;
        case ANVIL_MIR_OP_FRAME_ADDR:
        case ANVIL_MIR_OP_DYN_ALLOCA:
        case ANVIL_MIR_OP_INCOMING_STACK_ARG:
        case ANVIL_MIR_OP_CALL:
        case ANVIL_MIR_OP_CALL_STACK_ARG:
        case ANVIL_MIR_OP_SPILL_LOAD:
        case ANVIL_MIR_OP_SPILL_STORE:
        case ANVIL_MIR_OP_VA_START:
        case ANVIL_MIR_OP_ATOMIC:
        case ANVIL_MIR_OP_DECIMAL:
            return true;
        default:
            break;
        }
    }
    for (size_t index = first; index < end; index++) {
        if (anvil_mir_get_instr_info(mir, index, &info) && info.op == kind && !anvil_mir_set_instr_memory_location(mir, index, address, type->size))
            return false;
    }
    return true;
}

anvil_mir_func_t *anvil_ir_lower_function(anvil_ir_lower_t *lower)
{
    anvil_func_t *func = lower->func;
    lower->mir = anvil_mir_func_create(func->name);
    if (!lower->mir)
        return NULL;
    lower->decimal_area = -1;
    lower->sibling_calls = anvil_func_makes_sibling_calls(func);
    lower->incoming_stack_bytes = 0;
    lower->sibling_exit = NULL;
    anvil_mir_func_set_linkage(lower->mir, func->linkage);
    anvil_mir_func_set_cpu_features(lower->mir, anvil_ctx_get_cpu_features(func->owner_ctx));
    anvil_mir_func_set_cpu_model(lower->mir, anvil_ctx_get_cpu(func->owner_ctx));
    anvil_mir_func_set_stack_alignment(lower->mir, lower->stack_alignment);
    unsigned loop_max_skip;
    unsigned loop_align = anvil_ctx_loop_alignment(func->owner_ctx, &loop_max_skip);
    anvil_mir_func_set_loop_alignment(lower->mir, loop_align, loop_max_skip);
    anvil_mir_func_set_keep_frame_memory(lower->mir, func->owner_ctx && anvil_ctx_get_opt_level(func->owner_ctx) < ANVIL_OPT_BASIC);
    anvil_mir_func_set_fp_environment_kept(lower->mir, !anvil_func_fp_environment_free(func));
    anvil_mir_func_set_dump(lower->mir, func->owner_ctx ? func->owner_ctx->mir_dump : NULL);
    anvil_mir_func_share_alloc_fail(lower->mir, func->owner_ctx ? &func->owner_ctx->alloc_fail : NULL);
    anvil_mir_func_set_sched_model(lower->mir, anvil_ctx_schedule_model(func->owner_ctx));
    anvil_mir_func_set_memory_disjoint(lower->mir, lower_memory_disjoint);
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops = {0};
    anvil_branch_profile_t profile = {0};
    bool built = anvil_ir_legalize_operations(func) && anvil_opt_cfg_build(func, &cfg);
    bool profiled = built && anvil_loop_analysis_build(&cfg, &loops) && anvil_branch_profile_build(&cfg, &loops, &profile);
    lower->cfg = built ? &cfg : NULL;
    lower->profile = profiled ? &profile : NULL;
    bool ok = profiled && values_fit_stack(lower) && anvil_opt_cfg_build_layout(&cfg, &loops, profile.cold) && anvil_lower_create_blocks(lower->mir, func, &lower->blocks) &&
              anvil_mir_set_current_block(lower->mir, anvil_lower_block_get(&lower->blocks, func->entry)) && lower->lower_params(lower) &&
              anvil_ir_prepare_phis(lower) && anvil_ir_plan_reversed_accesses(lower) && anvil_ir_plan_shifted_indices(lower);
    /* Blocks that rarely run (cold, calling a cold or noreturn function, or
     * leading only to such blocks) are cold in MachineIR too. */
    for (size_t block = 0; ok && block < cfg.count; block++) {
        anvil_mir_block_t mir_block = profile.cold[block] ? anvil_lower_block_get(&lower->blocks, cfg.blocks[block]) : ANVIL_MIR_NO_BLOCK;
        ok = mir_block == ANVIL_MIR_NO_BLOCK || anvil_mir_set_block_cold(lower->mir, mir_block, true);
    }
    for (size_t rank = 0; ok && rank < cfg.count; rank++) {
        anvil_block_t *block = cfg.blocks[cfg.layout[rank]];
        anvil_mir_block_t mir_block = anvil_lower_block_get(&lower->blocks, block);
        ok = mir_block != ANVIL_MIR_NO_BLOCK && anvil_mir_set_current_block(lower->mir, mir_block);
        for (anvil_instr_t *instr = block->first; ok && instr; instr = instr->next) {
            size_t first = anvil_mir_num_instrs(lower->mir);
            anvil_mir_func_set_debug_loc(lower->mir, instr->loc);
            ok = anvil_ir_lower_instr(lower, instr) && anvil_mir_annotate_memory(lower->mir, first, &instr->memory_access) &&
                 lower_memory_location(lower->mir, first, instr) &&
                 (instr->op != ANVIL_OP_CALL || anvil_mir_annotate_call_effects(lower->mir, first, anvil_instr_call_effects(instr) & ANVIL_EFFECT_ALL));
        }
    }
    anvil_branch_profile_destroy(&profile);
    anvil_loop_analysis_destroy(&loops);
    anvil_mir_func_set_debug_loc(lower->mir, ANVIL_DEBUG_NO_LOC);
    if (built)
        anvil_opt_cfg_destroy(&cfg);
    lower->cfg = NULL;
    lower->profile = NULL;
    anvil_ir_lower_destroy(lower);
    if (!ok) {
        anvil_mir_func_destroy(lower->mir);
        lower->mir = NULL;
    }
    return lower->mir;
}
