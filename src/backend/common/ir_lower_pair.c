/* Lowering shared by every back end of SELECT and, on targets whose general
 * registers hold 32 bits, of the operations, conversions and accesses on
 * 64-bit values, which travel as word pairs (ir_lower.h). */
#include "aggregate_mir.h"
#include "ir_lower.h"
#include "mir_isel.h"

static bool copy(anvil_ir_lower_t *lower, anvil_mir_vreg_t def, anvil_mir_vreg_t value)
{
    anvil_mir_vreg_t uses[] = {value};
    return anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_COPY, def, uses, 1);
}

/* Each word picks between `then_regs` and `else_regs` by branching: the
 * arms copy into `defs`, and lowering continues in the join block.  An arm
 * given in `late` (NULL: none) is lowered in its own block instead. */
static bool select_by_branch(anvil_ir_lower_t *lower, const anvil_block_t *parent, anvil_mir_vreg_t cond, const anvil_mir_vreg_t *then_regs,
                             const anvil_mir_vreg_t *else_regs, const anvil_mir_vreg_t *defs, size_t words, anvil_value_t *const *late)
{
    anvil_mir_block_t source = anvil_mir_current_block(lower->mir);
    anvil_mir_block_t arms[2] = {anvil_ir_new_block(lower, parent, "select"), anvil_ir_new_block(lower, parent, "select")};
    anvil_mir_block_t join = anvil_ir_new_block(lower, parent, "select");
    if (arms[0] == ANVIL_MIR_NO_BLOCK || arms[1] == ANVIL_MIR_NO_BLOCK || join == ANVIL_MIR_NO_BLOCK || !anvil_mir_set_current_block(lower->mir, source) ||
        !anvil_mir_add_cond_branch(lower->mir, cond, arms[0], arms[1]))
        return false;
    for (size_t arm = 0; arm < 2; arm++) {
        const anvil_mir_vreg_t *values = arm == 0 ? then_regs : else_regs;
        anvil_mir_vreg_t lowered[2];
        size_t lowered_words = 0;
        if (!anvil_mir_set_current_block(lower->mir, arms[arm]))
            return false;
        if (late && late[arm]) {
            if (!anvil_ir_value_regs(lower, late[arm], lowered, &lowered_words) || lowered_words != words)
                return false;
            values = lowered;
        }
        for (size_t word = 0; word < words; word++)
            if (!copy(lower, defs[word], values[word]))
                return false;
        if (!anvil_mir_add_branch(lower->mir, join))
            return false;
    }
    return anvil_mir_set_current_block(lower->mir, join);
}

bool anvil_ir_lower_select(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    if (instr->num_operands != 3 || !instr->result)
        return false;
    anvil_mir_vreg_t cond = anvil_ir_lower_value(lower, instr->operands[0]);
    if (cond == ANVIL_MIR_NO_VREG)
        return false;
    /* A whole vector chosen by one condition: a branch, as no target
     * selects a vector register by a scalar condition.  So is a scalar FP
     * select with a constant arm where the target branches around a copy
     * (fp_compare_select_classes: its condition is no FP compare of the
     * select's block), the constant lowered in its arm's block. */
    const anvil_value_t *test = instr->operands[0];
    const anvil_type_t *condition = test->type;
    anvil_type_t *type = instr->result->type;
    bool vector = type && type->kind == ANVIL_TYPE_VECTOR && condition && condition->kind != ANVIL_TYPE_VECTOR;
    bool fp_compare = test->kind == ANVIL_VAL_INSTR && test->data.instr && test->data.instr->op == ANVIL_OP_FCMP && test->data.instr->parent == instr->parent;
    bool fp_branch = anvil_type_is_floating(type) && (lower->fp_compare_select_classes & (1u << ANVIL_MIR_REG_FPR)) && !fp_compare;
    anvil_value_t *late[2] = {NULL, NULL};
    for (size_t arm = 0; arm < 2; arm++)
        if (fp_branch && instr->operands[arm + 1]->kind == ANVIL_VAL_CONST_FLOAT)
            late[arm] = instr->operands[arm + 1];
    anvil_mir_vreg_t then_regs[2] = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG}, else_regs[2] = {ANVIL_MIR_NO_VREG, ANVIL_MIR_NO_VREG}, defs[2];
    size_t then_words = 0, else_words = 0, words = 0;
    if ((!late[0] && !anvil_ir_value_regs(lower, instr->operands[1], then_regs, &then_words)) ||
        (!late[1] && !anvil_ir_value_regs(lower, instr->operands[2], else_regs, &else_words)) || !anvil_ir_result_regs(lower, instr->result, defs, &words) ||
        (!late[0] && then_words != words) || (!late[1] && else_words != words))
        return false;
    bool chosen = vector || late[0] || late[1] ? select_by_branch(lower, instr->parent, cond, then_regs, else_regs, defs, words, late)
                                               : anvil_ir_select_words(lower, instr->parent, cond, then_regs, else_regs, defs, words);
    return chosen && anvil_ir_record_regs(lower, instr->result, defs, words);
}

bool anvil_ir_select_words(anvil_ir_lower_t *lower, const anvil_block_t *parent, anvil_mir_vreg_t cond, const anvil_mir_vreg_t *then_regs,
                           const anvil_mir_vreg_t *else_regs, const anvil_mir_vreg_t *defs, size_t words)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->mir, defs[0]);
    if (!info)
        return false;
    if (!(lower->select_classes & (1u << info->reg_class)))
        return select_by_branch(lower, parent, cond, then_regs, else_regs, defs, words, NULL);
    for (size_t word = 0; word < words; word++) {
        anvil_mir_vreg_t uses[] = {cond, then_regs[word], else_regs[word]};
        if (!anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_SELECT, defs[word], uses, 3))
            return false;
    }
    return true;
}

static bool record_pair(anvil_ir_lower_t *lower, const anvil_value_t *value, anvil_wide_pair_t pair)
{
    return anvil_lower_wide_put(&lower->pairs, value, pair);
}

enum { PAIR_ORIGIN_SELECT_DEPTH = 4 };

/* The kind of a high half that is zero, the low half's sign, or both;
 * one both ways takes `other`'s kind where that is an extension, so that
 * two operands share it. */
static anvil_wide_origin_t extension_kind(bool zero_extended, bool sign_extended, anvil_wide_origin_t other)
{
    if (zero_extended && sign_extended)
        return other == ANVIL_WIDE_SEXT ? ANVIL_WIDE_SEXT : ANVIL_WIDE_ZEXT;
    return zero_extended ? ANVIL_WIDE_ZEXT : sign_extended ? ANVIL_WIDE_SEXT : ANVIL_WIDE_FULL;
}

/* A 64-bit operand extended from at most 32 bits, or whose facts give its
 * high half (codegen preparation's marks): that half is known.  A constant
 * is an extension of its low word when its high word is zero or that
 * word's sign.  A select of two extensions of one kind is one too: it
 * picks a whole pair, whose high word follows its low word (nested selects
 * up to `depth`). */
static anvil_wide_origin_t pair_origin(const anvil_value_t *value, anvil_wide_origin_t other, unsigned depth)
{
    if (value && value->kind == ANVIL_VAL_CONST_INT) {
        int64_t constant = value->data.i;
        return extension_kind((uint64_t)constant <= UINT32_MAX, anvil_mir_isel_fits_int32(constant), other);
    }
    const anvil_instr_t *def = value && value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (def && (def->upper_half_zero || def->upper_half_sign))
        return extension_kind(def->upper_half_zero, def->upper_half_sign, other);
    if (def && def->op == ANVIL_OP_SELECT && def->num_operands == 3 && depth > 0) {
        /* Each arm's kind decided with the other's, so that a constant arm
         * takes the kind of the extension beside it. */
        anvil_wide_origin_t second = pair_origin(def->operands[2], other, depth - 1);
        anvil_wide_origin_t first = pair_origin(def->operands[1], second == ANVIL_WIDE_FULL ? other : second, depth - 1);
        second = pair_origin(def->operands[2], first == ANVIL_WIDE_FULL ? other : first, depth - 1);
        return first == second ? first : ANVIL_WIDE_FULL;
    }
    if (!def || (def->op != ANVIL_OP_SEXT && def->op != ANVIL_OP_ZEXT) || def->num_operands != 1 || !def->operands[0]->type ||
        def->operands[0]->type->size > 4)
        return ANVIL_WIDE_FULL;
    return def->op == ANVIL_OP_SEXT ? ANVIL_WIDE_SEXT : ANVIL_WIDE_ZEXT;
}

/* Binary operations, shifts (by a count of any width) and compares. */
static bool pair_binary(anvil_ir_lower_t *lower, const anvil_instr_t *instr, anvil_mir_opcode_t mir_op)
{
    anvil_wide_pair_t a, b, out;
    anvil_value_t *count = instr->operands[1];
    bool shift = anvil_op_has(instr->op, ANVIL_OPF_COUNT);
    if (!instr->result || !anvil_ir_value_pair(lower, instr->operands[0], &a))
        return false;
    if (shift && !anvil_ir_is_pair(lower, count->type)) {
        b.hi = ANVIL_MIR_NO_VREG;
        b.lo = anvil_ir_lower_value(lower, count);
        b.lo = b.lo != ANVIL_MIR_NO_VREG ? anvil_ir_pointer_width(lower, b.lo, false) : ANVIL_MIR_NO_VREG;
        if (b.lo == ANVIL_MIR_NO_VREG)
            return false;
    } else if (!anvil_ir_value_pair(lower, count, &b)) {
        return false;
    }
    if (anvil_mir_op_is_any_compare(mir_op)) {
        if (anvil_ir_pair_branch_compare(lower, instr))
            return true;
        anvil_mir_vreg_t result = anvil_ir_bool_vreg(lower);
        return result != ANVIL_MIR_NO_VREG && anvil_wide_compare(lower->mir, mir_op, a, b, result) && anvil_lower_vreg_put(&lower->values, instr->result, result);
    }
    bool is_unsigned = anvil_wide_value_unsigned(instr->result);
    bool known = count->kind == ANVIL_VAL_CONST_INT;
    if (instr->op == ANVIL_OP_MUL) {
        anvil_ctx_t *ctx = lower->func->owner_ctx;
        bool multiply_high = anvil_vector_shape_cost(ctx, ANVIL_OP_UMULH, anvil_type_u32(ctx), ANVIL_VECTOR_SHAPE_SCALAR) &&
                             anvil_vector_shape_cost(ctx, ANVIL_OP_SMULH, anvil_type_i32(ctx), ANVIL_VECTOR_SHAPE_SCALAR);
        anvil_wide_origin_t a_origin = pair_origin(instr->operands[0], ANVIL_WIDE_FULL, PAIR_ORIGIN_SELECT_DEPTH);
        anvil_wide_origin_t b_origin = pair_origin(count, a_origin, PAIR_ORIGIN_SELECT_DEPTH);
        return anvil_wide_multiply(lower->mir, &lower->wide, a, a_origin, b, b_origin, multiply_high, is_unsigned, &out) &&
               record_pair(lower, instr->result, out);
    }
    if (instr->op == ANVIL_OP_ADD || instr->op == ANVIL_OP_SUB) {
        return anvil_wide_add_sub(lower->mir, instr->op == ANVIL_OP_SUB, a, pair_origin(instr->operands[0], ANVIL_WIDE_FULL, PAIR_ORIGIN_SELECT_DEPTH), b,
                                  pair_origin(count, ANVIL_WIDE_FULL, PAIR_ORIGIN_SELECT_DEPTH), is_unsigned, &out) &&
               record_pair(lower, instr->result, out);
    }
    anvil_wide_origin_t a_origin = shift ? pair_origin(instr->operands[0], ANVIL_WIDE_FULL, PAIR_ORIGIN_SELECT_DEPTH) : ANVIL_WIDE_FULL;
    bool ok = shift ? anvil_wide_shift(lower->mir, &lower->wide, instr->op, a, a_origin, b.lo, known, known ? count->data.i : 0, is_unsigned, &out)
                    : anvil_wide_binary(lower->mir, &lower->wide, instr->op, a, b, is_unsigned, &out);
    return ok && record_pair(lower, instr->result, out);
}

static bool pair_unary(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_wide_pair_t a, out;
    bool is_unsigned = anvil_wide_value_unsigned(instr->result);
    if (!anvil_ir_value_pair(lower, instr->operands[0], &a))
        return false;
    bool ok = instr->op == ANVIL_OP_NEG ? anvil_wide_neg(lower->mir, a, is_unsigned, &out) : instr->op == ANVIL_OP_NOT && anvil_wide_not(lower->mir, a, is_unsigned, &out);
    return ok && record_pair(lower, instr->result, out);
}


/* Conversions to, from or between word pairs. */
static bool pair_cast(anvil_ir_lower_t *lower, const anvil_instr_t *instr, anvil_mir_opcode_t mir_op)
{
    anvil_value_t *source = instr->operands[0];
    anvil_type_t *to = instr->result->type;
    bool from_fp = mir_op == ANVIL_MIR_OP_FPTOSI || mir_op == ANVIL_MIR_OP_FPTOUI;
    bool to_fp = mir_op == ANVIL_MIR_OP_SITOFP || mir_op == ANVIL_MIR_OP_UITOFP;
    anvil_wide_pair_t a, out;
    if (!anvil_ir_is_pair(lower, source->type)) {
        /* To 64 bits: an extension (a pointer zero-extends) or an FP conversion. */
        anvil_mir_vreg_t value = anvil_ir_lower_value(lower, source);
        const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->mir, value);
        /* A double's image: the words of a floating register. */
        if (mir_op == ANVIL_MIR_OP_BITCAST && info && info->reg_class == ANVIL_MIR_REG_FPR)
            return anvil_ir_fp_to_words(lower, value, anvil_wide_value_unsigned(instr->result), &out) && record_pair(lower, instr->result, out);
        if (!info || (info->reg_class != ANVIL_MIR_REG_GPR) != from_fp)
            return false;
        /* A boolean's sign extension is its zero extension negated (it
         * lives as a byte holding 0 or 1). */
        bool boolean = mir_op == ANVIL_MIR_OP_SEXT && source->type->kind == ANVIL_TYPE_I1;
        bool is_unsigned = anvil_wide_value_unsigned(instr->result);
        bool ok = (from_fp ? anvil_wide_from_fp(lower->mir, &lower->wide, value, mir_op == ANVIL_MIR_OP_FPTOUI, &out)
                           : anvil_wide_extend(lower->mir, value, mir_op == ANVIL_MIR_OP_SEXT && !boolean, is_unsigned, &out));
        if (ok && boolean) {
            anvil_wide_pair_t extended = out;
            ok = anvil_wide_neg(lower->mir, extended, is_unsigned, &out);
        }
        return ok && record_pair(lower, instr->result, out);
    }
    if (anvil_ir_is_pair(lower, to)) {
        /* Same width: the words carry over, and a constant stays one. */
        int64_t constant = 0;
        if (mir_op != ANVIL_MIR_OP_BITCAST && mir_op != ANVIL_MIR_OP_ZEXT && mir_op != ANVIL_MIR_OP_SEXT && mir_op != ANVIL_MIR_OP_TRUNC)
            return false;
        if (source->kind == ANVIL_VAL_CONST_INT || anvil_lower_constant_get(&lower->constants, source, &constant))
            return anvil_lower_constant_put(&lower->constants, instr->result, source->kind == ANVIL_VAL_CONST_INT ? source->data.i : constant);
        return anvil_ir_value_pair(lower, source, &a) && record_pair(lower, instr->result, a);
    }
    /* From 64 bits: the low word (a truncation, a pointer) or an FP conversion. */
    uint16_t bits = (uint16_t)(anvil_type_size(to) * 8);
    anvil_mir_vreg_t result = ANVIL_MIR_NO_VREG;
    if (!anvil_ir_value_pair(lower, source, &a))
        return false;
    if (to_fp)
        return anvil_wide_to_fp(lower->mir, &lower->wide, a, mir_op == ANVIL_MIR_OP_UITOFP, bits, &result) && anvil_lower_vreg_put(&lower->values, instr->result, result);
    if (mir_op == ANVIL_MIR_OP_BITCAST && anvil_type_is_floating(to)) {
        result = lower->vreg_for_type(lower, to);
        return result != ANVIL_MIR_NO_VREG && anvil_ir_words_to_fp(lower, a, result) && anvil_lower_vreg_put(&lower->values, instr->result, result);
    }
    if (anvil_type_is_floating(to))
        return false;
    if (to->kind == ANVIL_TYPE_I1) {
        result = lower->vreg_for_type(lower, to);
        if (!anvil_ir_low_bit(lower, anvil_wide_truncate(lower->mir, a, 8, false), result))
            return false;
    } else
        result = anvil_wide_truncate(lower->mir, a, bits, to->is_signed);
    return result != ANVIL_MIR_NO_VREG && anvil_lower_vreg_put(&lower->values, instr->result, result);
}

static bool big_endian(const anvil_ir_lower_t *lower)
{
    const anvil_arch_info_t *info = anvil_ctx_get_arch_info(lower->func->owner_ctx);
    return info && info->endian == ANVIL_ENDIAN_BIG;
}

/* A pair's words in memory order: the high word first on a big-endian
 * target. */
static void memory_order(const anvil_ir_lower_t *lower, anvil_wide_pair_t pair, anvil_mir_vreg_t words[2])
{
    bool high_first = big_endian(lower);
    words[0] = high_first ? pair.hi : pair.lo;
    words[1] = high_first ? pair.lo : pair.hi;
}

/* A frame object for a double's image, and its address. */
static anvil_mir_vreg_t image_object(anvil_ir_lower_t *lower)
{
    anvil_agg_target_t target = {lower->pointer_bits / 8, big_endian(lower), lower->stack_alignment};
    return anvil_agg_frame_object(lower->mir, 2 * ANVIL_IR_PAIR_WORD_BYTES, ANVIL_IR_PAIR_WORD_BYTES, target);
}

static bool is_double_fpr(const anvil_ir_lower_t *lower, anvil_mir_vreg_t value)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(lower->mir, value);
    return info && info->reg_class == ANVIL_MIR_REG_FPR && info->size_bits == 2 * ANVIL_IR_PAIR_WORD_BYTES * CHAR_BIT;
}

bool anvil_ir_fp_to_words(anvil_ir_lower_t *lower, anvil_mir_vreg_t value, bool is_unsigned, anvil_wide_pair_t *words)
{
    if (!is_double_fpr(lower, value) || !anvil_wide_new(lower->mir, is_unsigned, words))
        return false;
    anvil_mir_vreg_t object = image_object(lower), order[2];
    anvil_mir_vreg_t stored[] = {value, object};
    memory_order(lower, *words, order);
    if (object == ANVIL_MIR_NO_VREG || !anvil_ir_add_access(lower, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2, 0))
        return false;
    for (int word = 0; word < 2; word++) {
        anvil_mir_vreg_t loaded[] = {object};
        if (!anvil_ir_add_access(lower, ANVIL_MIR_OP_LOAD, order[word], loaded, 1, word * ANVIL_IR_PAIR_WORD_BYTES))
            return false;
    }
    return true;
}

bool anvil_ir_words_to_fp(anvil_ir_lower_t *lower, anvil_wide_pair_t words, anvil_mir_vreg_t value)
{
    if (!is_double_fpr(lower, value) || words.hi == ANVIL_MIR_NO_VREG || words.lo == ANVIL_MIR_NO_VREG)
        return false;
    anvil_mir_vreg_t object = image_object(lower), order[2];
    memory_order(lower, words, order);
    if (object == ANVIL_MIR_NO_VREG)
        return false;
    for (int word = 0; word < 2; word++) {
        anvil_mir_vreg_t stored[] = {order[word], object};
        if (!anvil_ir_add_access(lower, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, stored, 2, word * ANVIL_IR_PAIR_WORD_BYTES))
            return false;
    }
    anvil_mir_vreg_t loaded[] = {object};
    return anvil_ir_add_access(lower, ANVIL_MIR_OP_LOAD, value, loaded, 1, 0);
}

static bool pair_load(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_vreg_t base, words[2];
    int64_t displacement;
    anvil_wide_pair_t pair;
    if (!anvil_ir_access_address(lower, instr->operands[0], ANVIL_IR_PAIR_WORD_BYTES, ANVIL_IR_PAIR_WORD_BYTES, &base, &displacement) ||
        !anvil_wide_new(lower->mir, anvil_wide_value_unsigned(instr->result), &pair))
        return false;
    memory_order(lower, pair, words);
    for (int word = 0; word < 2; word++) {
        anvil_mir_vreg_t uses[] = {base};
        if (!anvil_ir_add_access(lower, ANVIL_MIR_OP_LOAD, words[word], uses, 1, displacement + word * ANVIL_IR_PAIR_WORD_BYTES))
            return false;
    }
    return record_pair(lower, instr->result, pair);
}

static bool pair_store(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_vreg_t base, words[2];
    int64_t displacement;
    anvil_wide_pair_t pair;
    if (!anvil_ir_access_address(lower, instr->operands[1], ANVIL_IR_PAIR_WORD_BYTES, ANVIL_IR_PAIR_WORD_BYTES, &base, &displacement) ||
        !anvil_ir_value_pair(lower, instr->operands[0], &pair))
        return false;
    memory_order(lower, pair, words);
    for (int word = 0; word < 2; word++) {
        anvil_mir_vreg_t uses[] = {words[word], base};
        if (!anvil_ir_add_access(lower, ANVIL_MIR_OP_STORE, ANVIL_MIR_NO_VREG, uses, 2, displacement + word * ANVIL_IR_PAIR_WORD_BYTES))
            return false;
    }
    return true;
}

bool anvil_ir_pair_instr(const anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_opcode_t mir_op;
    if (!lower->pair_type)
        return false;
    switch (instr->op) {
    case ANVIL_OP_LOAD:
        return instr->num_operands == 1 && instr->result && anvil_ir_is_pair(lower, instr->result->type);
    case ANVIL_OP_STORE:
        return instr->num_operands == 2 && anvil_ir_is_pair(lower, instr->operands[0]->type);
    default:
        break;
    }
    bool operation = (instr->num_operands == 2 && anvil_ir_binary_op(instr->op, &mir_op)) || (instr->num_operands == 1 && anvil_ir_unary_op(instr->op, &mir_op)) ||
                     (instr->num_operands == 1 && anvil_ir_cast_op(instr->op, &mir_op) && !anvil_cast_keeps_value(instr));
    if (!operation)
        return false;
    /* A count may be wider than the value it shifts or rotates. */
    size_t operands = anvil_op_has(instr->op, ANVIL_OPF_COUNT) ? 1 : instr->num_operands;
    for (size_t operand = 0; operand < operands; operand++)
        if (anvil_ir_is_pair(lower, instr->operands[operand]->type))
            return true;
    return instr->result && anvil_ir_is_pair(lower, instr->result->type);
}

bool anvil_ir_lower_pair_instr(anvil_ir_lower_t *lower, const anvil_instr_t *instr)
{
    anvil_mir_opcode_t mir_op;
    if (instr->op == ANVIL_OP_LOAD)
        return pair_load(lower, instr);
    if (instr->op == ANVIL_OP_STORE)
        return pair_store(lower, instr);
    if (!instr->result)
        return false;
    if (instr->num_operands == 2 && anvil_ir_binary_op(instr->op, &mir_op))
        return pair_binary(lower, instr, mir_op);
    if (instr->num_operands == 1 && anvil_ir_unary_op(instr->op, &mir_op))
        return pair_unary(lower, instr);
    return instr->num_operands == 1 && anvil_ir_cast_op(instr->op, &mir_op) && pair_cast(lower, instr, mir_op);
}

bool anvil_ir_pair_branch_compare(const anvil_ir_lower_t *lower, const anvil_instr_t *compare)
{
    anvil_mir_opcode_t op;
    anvil_wide_test_t tests[3];
    const anvil_instr_t *branch = compare->next;
    if (!compare->result || compare->num_operands != 2 || !anvil_ir_binary_op(compare->op, &op) || !anvil_wide_compare_tests(op, tests) ||
        !branch || branch->op != ANVIL_OP_BR_COND || branch->num_operands != 1 || branch->operands[0] != compare->result ||
        !anvil_ir_is_pair(lower, compare->operands[0]->type))
        return false;
    size_t readers = 0;
    for (const anvil_block_t *block = lower->func->blocks; block && readers < 2; block = block->next)
        for (const anvil_instr_t *instr = block->first; instr && readers < 2; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands; operand++)
                readers += instr->operands[operand] == compare->result;
    return readers == 1;
}

bool anvil_ir_lower_pair_branch(anvil_ir_lower_t *lower, const anvil_instr_t *branch)
{
    const anvil_instr_t *compare = branch->operands[0]->data.instr;
    anvil_mir_opcode_t op;
    anvil_wide_test_t tests[3];
    anvil_wide_pair_t a, b;
    size_t count = anvil_ir_binary_op(compare->op, &op) ? anvil_wide_compare_tests(op, tests) : 0;
    if (!count || !anvil_ir_value_pair(lower, compare->operands[0], &a) || !anvil_ir_value_pair(lower, compare->operands[1], &b))
        return false;
    /* Each test's compare first, so its block follows this one in the
     * layout (blocks are ordered by their first instruction), ahead of the
     * edge blocks; the branches after the targets exist. */
    anvil_mir_block_t blocks[3] = {anvil_mir_current_block(lower->mir), ANVIL_MIR_NO_BLOCK, ANVIL_MIR_NO_BLOCK};
    anvil_mir_vreg_t outcomes[3];
    for (size_t test = 0; test < count; test++) {
        if (test && (blocks[test] = anvil_ir_new_block(lower, branch->parent, "pair_test")) == ANVIL_MIR_NO_BLOCK)
            return false;
        anvil_mir_vreg_t uses[] = {tests[test].high ? a.hi : a.lo, tests[test].high ? b.hi : b.lo};
        outcomes[test] = anvil_ir_bool_vreg(lower);
        if (!anvil_mir_set_current_block(lower->mir, blocks[test]) || outcomes[test] == ANVIL_MIR_NO_VREG ||
            !anvil_mir_add_instr(lower->mir, tests[test].op, outcomes[test], uses, 2))
            return false;
    }
    anvil_mir_block_t on_true = anvil_ir_edge_target(lower, branch->parent, branch->true_block);
    anvil_mir_block_t on_false = on_true != ANVIL_MIR_NO_BLOCK ? anvil_ir_edge_target(lower, branch->parent, branch->false_block) : ANVIL_MIR_NO_BLOCK;
    /* A side ending the compare weighs as its outcome is likely, one going
     * on to another test as a certain outcome: the likely way through the
     * tests stays the likely one. */
    uint32_t taken = anvil_ir_successor_probability(lower, branch, 0);
    for (size_t test = 0; on_false != ANVIL_MIR_NO_BLOCK && test < count; test++) {
        anvil_mir_block_t targets[2];
        uint64_t weights[2];
        int outcome[] = {tests[test].if_true, tests[test].if_false};
        for (size_t side = 0; side < 2; side++) {
            targets[side] = outcome[side] == ANVIL_WIDE_TRUE ? on_true : outcome[side] == ANVIL_WIDE_FALSE ? on_false : blocks[outcome[side]];
            weights[side] = outcome[side] == ANVIL_WIDE_TRUE ? taken : outcome[side] == ANVIL_WIDE_FALSE ? ANVIL_PROB_ONE - taken : ANVIL_PROB_ONE;
        }
        if (!anvil_mir_set_current_block(lower->mir, blocks[test]) || !anvil_mir_add_cond_branch(lower->mir, outcomes[test], targets[0], targets[1]))
            return false;
        if (taken)
            anvil_mir_note_branch_probability(lower->mir, anvil_probability_ratio(weights[0], weights[0] + weights[1]));
    }
    return on_false != ANVIL_MIR_NO_BLOCK;
}
