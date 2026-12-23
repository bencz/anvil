/* Floating point on a CPU without an FPU (anvil_ir_lower_t.soft_float): a
 * float is its bits in a general register, a double its bits in a word pair
 * (high word: sign, exponent and the top of the fraction), and every
 * operation but a sign change calls the run-time library through the
 * target's helper convention (wide.call_helper, wide.helpers). */

#include "ir_lower.h"
#include "narrow_mir.h"

static bool is_double(const anvil_type_t *type)
{
    return type && type->kind == ANVIL_TYPE_F64;
}

bool anvil_ir_soft_float_instr(const anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    if (!lower->soft_float)
        return false;
    switch (instr->op) {
    case ANVIL_OP_FADD:
    case ANVIL_OP_FSUB:
    case ANVIL_OP_FMUL:
    case ANVIL_OP_FDIV:
    case ANVIL_OP_FNEG:
    case ANVIL_OP_FABS:
    case ANVIL_OP_FPEXT:
    case ANVIL_OP_FPTRUNC:
    case ANVIL_OP_SITOFP:
    case ANVIL_OP_UITOFP:
        return instr->result && anvil_type_is_floating(instr->result->type);
    case ANVIL_OP_FCMP:
    case ANVIL_OP_FPTOSI:
    case ANVIL_OP_FPTOUI:
        return instr->num_operands > 0 && anvil_type_is_floating(instr->operands[0]->type);
    case ANVIL_OP_BITCAST:
        return instr->num_operands == 1 && instr->result && (anvil_type_is_floating(instr->result->type) || anvil_type_is_floating(instr->operands[0]->type));
    default:
        return false;
    }
}

/* A value as a helper operand: a pair, or one register (in lo). */
static bool helper_operand(anvil_ir_lower_t *lower, anvil_value_t *value, anvil_wide_pair_t *operand)
{
    anvil_mir_vreg_t regs[2];
    size_t count;
    if (!anvil_ir_value_regs(lower, value, regs, &count))
        return false;
    *operand = count == 2 ? (anvil_wide_pair_t){regs[0], regs[1]} : (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, regs[0]};
    return true;
}

static bool call_helper(anvil_ir_lower_t *lower, const char *name, const anvil_wide_pair_t *args, size_t num_args, anvil_wide_pair_t result)
{
    return name && lower->wide.call_helper && lower->wide.call_helper(lower->wide.ctx, name, args, num_args, result);
}

/* The instruction's result from helper `name` of its operands. */
static bool helper_result(anvil_ir_lower_t *lower, const anvil_instr_t *instr, const char *name, const anvil_wide_pair_t *args, size_t num_args)
{
    anvil_mir_vreg_t regs[2];
    size_t count;
    if (!anvil_ir_result_regs(lower, instr->result, regs, &count))
        return false;
    anvil_wide_pair_t result = count == 2 ? (anvil_wide_pair_t){regs[0], regs[1]} : (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, regs[0]};
    return call_helper(lower, name, args, num_args, result) && anvil_ir_record_regs(lower, instr->result, regs, count);
}

static anvil_mir_vreg_t word_constant(anvil_ir_lower_t *lower, int64_t value)
{
    anvil_mir_vreg_t vreg = anvil_mir_add_vreg_typed(lower->mir, ANVIL_MIR_REG_GPR, 32, true);
    return vreg != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(lower->mir, ANVIL_MIR_OP_MOV, vreg, value) ? vreg : ANVIL_MIR_NO_VREG;
}

/* FNEG flips the sign bit, FABS clears it: the top bit of the high word. */
static bool lower_sign(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_vreg_t value[2], result[2];
    size_t count, result_count;
    if (!anvil_ir_value_regs(lower, instr->operands[0], value, &count) || !anvil_ir_result_regs(lower, instr->result, result, &result_count) ||
        count != result_count)
        return false;
    bool negate = instr->op == ANVIL_OP_FNEG;
    anvil_mir_vreg_t mask = word_constant(lower, negate ? INT32_MIN : INT32_MAX);
    anvil_mir_vreg_t uses[] = {value[0], mask};
    if (mask == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr(lower->mir, negate ? ANVIL_MIR_OP_XOR : ANVIL_MIR_OP_AND, result[0], uses, 2))
        return false;
    anvil_mir_vreg_t low[] = {value[1]};
    if (count == 2 && !anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_COPY, result[1], low, 1))
        return false;
    return anvil_ir_record_regs(lower, instr->result, result, count);
}

/* `def` = (helper `name` of a and b) `compare` 0. */
static bool compare_call(anvil_ir_lower_t *lower, const char *name, const anvil_wide_pair_t args[2], anvil_mir_opcode_t compare, anvil_mir_vreg_t def)
{
    anvil_mir_vreg_t outcome = anvil_mir_add_vreg_typed(lower->mir, ANVIL_MIR_REG_GPR, 32, true);
    if (outcome == ANVIL_MIR_NO_VREG || !call_helper(lower, name, args, 2, (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, outcome}))
        return false;
    anvil_mir_vreg_t zero = word_constant(lower, 0);
    anvil_mir_vreg_t uses[] = {outcome, zero};
    return zero != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(lower->mir, compare, def, uses, 2);
}

typedef enum { ROUTINE_EQ, ROUTINE_NE, ROUTINE_LT, ROUTINE_LE, ROUTINE_GT, ROUTINE_GE, ROUTINE_UNORD } compare_routine_t;

static const char *routine_name(const anvil_runtime_helpers_t *helpers, compare_routine_t routine, int d)
{
    const char *const *names[] = {helpers->fp_eq, helpers->fp_ne, helpers->fp_lt, helpers->fp_le, helpers->fp_gt, helpers->fp_ge, helpers->fp_unord};
    return names[routine][d];
}

/* Each predicate as one compare routine's result against zero (the
 * routines' results for unordered operands make the U forms the inverses
 * of the O ones). */
static const struct {
    anvil_fcmp_pred_t predicate;
    compare_routine_t routine;
    anvil_mir_opcode_t compare;
} fcmp_rules[] = {
    {ANVIL_FCMP_OEQ, ROUTINE_EQ, ANVIL_MIR_OP_CMP_EQ},    {ANVIL_FCMP_UNE, ROUTINE_NE, ANVIL_MIR_OP_CMP_NE},
    {ANVIL_FCMP_OLT, ROUTINE_LT, ANVIL_MIR_OP_CMP_LT},    {ANVIL_FCMP_OLE, ROUTINE_LE, ANVIL_MIR_OP_CMP_LE},
    {ANVIL_FCMP_OGT, ROUTINE_GT, ANVIL_MIR_OP_CMP_GT},    {ANVIL_FCMP_OGE, ROUTINE_GE, ANVIL_MIR_OP_CMP_GE},
    {ANVIL_FCMP_ULT, ROUTINE_GE, ANVIL_MIR_OP_CMP_LT},    {ANVIL_FCMP_ULE, ROUTINE_GT, ANVIL_MIR_OP_CMP_LE},
    {ANVIL_FCMP_UGT, ROUTINE_LE, ANVIL_MIR_OP_CMP_GT},    {ANVIL_FCMP_UGE, ROUTINE_LT, ANVIL_MIR_OP_CMP_GE},
    {ANVIL_FCMP_UNO, ROUTINE_UNORD, ANVIL_MIR_OP_CMP_NE}, {ANVIL_FCMP_ORD, ROUTINE_UNORD, ANVIL_MIR_OP_CMP_EQ},
};

/* FCMP: a constant, one routine's result against zero, or for ONE
 * (ordered and not equal) and UEQ (unordered or equal) two of them. */
static bool lower_compare(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    const anvil_runtime_helpers_t *helpers = lower->wide.helpers;
    anvil_wide_pair_t args[2];
    anvil_mir_vreg_t def = anvil_ir_bool_vreg(lower);
    if (!helpers || instr->num_operands != 2 || def == ANVIL_MIR_NO_VREG)
        return false;
    anvil_fcmp_pred_t predicate = instr->fcmp_pred;
    if (predicate == ANVIL_FCMP_FALSE || predicate == ANVIL_FCMP_TRUE)
        return anvil_mir_add_instr_imm(lower->mir, ANVIL_MIR_OP_MOV, def, predicate == ANVIL_FCMP_TRUE) && anvil_lower_vreg_put(&lower->values, instr->result, def);
    if (!helper_operand(lower, instr->operands[0], &args[0]) || !helper_operand(lower, instr->operands[1], &args[1]))
        return false;
    int d = is_double(instr->operands[0]->type);
    if (predicate == ANVIL_FCMP_ONE || predicate == ANVIL_FCMP_UEQ) {
        bool one = predicate == ANVIL_FCMP_ONE;
        anvil_mir_vreg_t ordered = anvil_ir_bool_vreg(lower), equal = anvil_ir_bool_vreg(lower);
        anvil_mir_vreg_t uses[] = {ordered, equal};
        return ordered != ANVIL_MIR_NO_VREG && equal != ANVIL_MIR_NO_VREG &&
               compare_call(lower, helpers->fp_unord[d], args, one ? ANVIL_MIR_OP_CMP_EQ : ANVIL_MIR_OP_CMP_NE, ordered) &&
               compare_call(lower, helpers->fp_ne[d], args, one ? ANVIL_MIR_OP_CMP_NE : ANVIL_MIR_OP_CMP_EQ, equal) &&
               anvil_mir_add_instr(lower->mir, one ? ANVIL_MIR_OP_AND : ANVIL_MIR_OP_OR, def, uses, 2) && anvil_lower_vreg_put(&lower->values, instr->result, def);
    }
    for (size_t i = 0; i < sizeof(fcmp_rules) / sizeof(fcmp_rules[0]); i++)
        if (fcmp_rules[i].predicate == predicate)
            return compare_call(lower, routine_name(helpers, fcmp_rules[i].routine, d), args, fcmp_rules[i].compare, def) &&
                   anvil_lower_vreg_put(&lower->values, instr->result, def);
    return false;
}

/* SITOFP, UITOFP: a narrow integer extended to its word first. */
static bool lower_from_int(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    bool is_unsigned = instr->op == ANVIL_OP_UITOFP;
    bool wide = anvil_ir_is_pair(lower, instr->operands[0]->type);
    anvil_wide_pair_t arg;
    if (!helper_operand(lower, instr->operands[0], &arg))
        return false;
    if (!wide && (arg.lo = anvil_mir_extend_gpr(lower->mir, arg.lo, 32, !is_unsigned)) == ANVIL_MIR_NO_VREG)
        return false;
    return helper_result(lower, instr, anvil_runtime_int_to_fp(lower->wide.helpers, is_unsigned, wide, is_double(instr->result->type)), &arg, 1);
}

/* FPTOSI, FPTOUI: a narrow result truncated from the word the routine
 * returns, an i1 its low bit. */
static bool lower_to_int(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    bool is_unsigned = instr->op == ANVIL_OP_FPTOUI || instr->result->type->kind == ANVIL_TYPE_I1;
    anvil_wide_pair_t arg;
    if (!helper_operand(lower, instr->operands[0], &arg))
        return false;
    const char *name = anvil_runtime_fp_to_int(lower->wide.helpers, is_unsigned, anvil_ir_is_pair(lower, instr->result->type), is_double(instr->operands[0]->type));
    if (anvil_ir_is_pair(lower, instr->result->type))
        return helper_result(lower, instr, name, &arg, 1);
    anvil_mir_vreg_t word = anvil_mir_add_vreg_typed(lower->mir, ANVIL_MIR_REG_GPR, 32, !is_unsigned);
    if (word == ANVIL_MIR_NO_VREG || !call_helper(lower, name, &arg, 1, (anvil_wide_pair_t){ANVIL_MIR_NO_VREG, word}))
        return false;
    anvil_mir_vreg_t def = lower->vreg_for_type(lower, instr->result->type);
    if (def == ANVIL_MIR_NO_VREG)
        return false;
    if (instr->result->type->kind == ANVIL_TYPE_I1) {
        if (!anvil_ir_low_bit(lower, anvil_ir_resize(lower, word, 8), def))
            return false;
    } else {
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->mir, def);
        anvil_mir_vreg_t resized = info ? anvil_ir_resize(lower, word, info->size_bits) : ANVIL_MIR_NO_VREG;
        anvil_mir_vreg_t uses[] = {resized};
        if (resized == ANVIL_MIR_NO_VREG || !anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_COPY, def, uses, 1))
            return false;
    }
    return anvil_lower_vreg_put(&lower->values, instr->result, def);
}

/* A bitcast keeps the registers: the bits are already the value's. */
static bool lower_bitcast(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_vreg_t regs[2];
    size_t count;
    return anvil_ir_value_regs(lower, instr->operands[0], regs, &count) && count == (anvil_ir_is_pair(lower, instr->result->type) ? 2u : 1u) &&
           anvil_ir_record_regs(lower, instr->result, regs, count);
}

bool anvil_ir_lower_soft_float(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    const anvil_runtime_helpers_t *helpers = lower->wide.helpers;
    if (!helpers || !instr->result || instr->num_operands == 0)
        return false;
    int d = is_double(instr->result->type);
    anvil_wide_pair_t args[2];
    const char *name;
    switch (instr->op) {
    case ANVIL_OP_FADD:
    case ANVIL_OP_FSUB:
    case ANVIL_OP_FMUL:
    case ANVIL_OP_FDIV:
        name = instr->op == ANVIL_OP_FADD   ? helpers->fp_add[d]
               : instr->op == ANVIL_OP_FSUB ? helpers->fp_sub[d]
               : instr->op == ANVIL_OP_FMUL ? helpers->fp_mul[d]
                                            : helpers->fp_div[d];
        return instr->num_operands == 2 && helper_operand(lower, instr->operands[0], &args[0]) && helper_operand(lower, instr->operands[1], &args[1]) &&
               helper_result(lower, instr, name, args, 2);
    case ANVIL_OP_FNEG:
    case ANVIL_OP_FABS:
        return lower_sign(lower, instr);
    case ANVIL_OP_FCMP:
        return lower_compare(lower, instr);
    case ANVIL_OP_FPEXT:
    case ANVIL_OP_FPTRUNC:
        if (is_double(instr->operands[0]->type) == is_double(instr->result->type))
            return lower_bitcast(lower, instr);
        name = instr->op == ANVIL_OP_FPEXT ? helpers->fp_extend : helpers->fp_truncate;
        return helper_operand(lower, instr->operands[0], &args[0]) && helper_result(lower, instr, name, args, 1);
    case ANVIL_OP_SITOFP:
    case ANVIL_OP_UITOFP:
        return lower_from_int(lower, instr);
    case ANVIL_OP_FPTOSI:
    case ANVIL_OP_FPTOUI:
        return lower_to_int(lower, instr);
    case ANVIL_OP_BITCAST:
        return lower_bitcast(lower, instr);
    default:
        return false;
    }
}
