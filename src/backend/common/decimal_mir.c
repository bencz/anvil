#include "decimal_mir.h"
#include "ir_lower.h"

bool anvil_decimal_call_operands(const anvil_instr_t *call, anvil_decimal_routine_t routine, anvil_decimal_operand_t *operands)
{
    unsigned count = anvil_decimal_operand_count(routine);
    bool takes_integer = routine == ANVIL_DECIMAL_FROM_INT;
    if (call->op != ANVIL_OP_CALL || call->num_operands != 1 + 2 * count + takes_integer || !call->result)
        return false;
    for (unsigned i = 0; i < count; i++) {
        const anvil_value_t *descriptor = call->operands[2 + 2 * i];
        if (descriptor->kind != ANVIL_VAL_CONST_INT)
            return false;
        operands[i] = anvil_decimal_operand_of((uint32_t)descriptor->data.i);
    }
    return true;
}

int anvil_ir_lower_decimal_area(anvil_ir_lower_t *lower, size_t area_bytes)
{
    if (lower->decimal_area < 0)
        lower->decimal_area = anvil_mir_add_frame_slot(lower->mir, area_bytes, lower->stack_alignment);
    /* A target asks for one size; a larger one later would not fit the slot made. */
    anvil_mir_frame_slot_info_t slot;
    if (lower->decimal_area >= 0 &&
        (!anvil_mir_get_frame_slot_info(lower->mir, lower->decimal_area, &slot) || slot.size_bytes < area_bytes))
        return -1;
    return lower->decimal_area;
}

bool anvil_ir_lower_decimal(anvil_ir_lower_t *lower, anvil_instr_t *call, anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands,
                            size_t area_bytes)
{
    unsigned count = anvil_decimal_operand_count(routine);
    size_t num_uses = count + (routine == ANVIL_DECIMAL_FROM_INT);
    anvil_mir_vreg_t uses[DECIMAL_MIR_OPERANDS + 1];
    for (size_t i = 0; i < num_uses; i++)
        if ((uses[i] = anvil_ir_lower_value(lower, call->operands[1 + 2 * i])) == ANVIL_MIR_NO_VREG)
            return false;
    int slot = anvil_ir_lower_decimal_area(lower, area_bytes);
    anvil_mir_vreg_t result = lower->vreg_for_type(lower, call->result->type);
    return slot >= 0 && result != ANVIL_MIR_NO_VREG &&
           anvil_mir_add_decimal(lower->mir, result, uses, num_uses, anvil_decimal_mir_imm(routine, operands, count), slot) &&
           anvil_lower_vreg_put(&lower->values, call->result, result);
}
