#include "wide_mir.h"
#include "mir_isel.h"

static anvil_mir_vreg_t word(anvil_mir_func_t *mir, bool is_signed)
{
    return anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 32, is_signed);
}

static anvil_mir_vreg_t boolean(anvil_mir_func_t *mir)
{
    return anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, 8, false);
}

static bool op2(anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    anvil_mir_vreg_t uses[] = {a, b};
    return def != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(mir, op, def, uses, 2);
}

static bool op1(anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t a)
{
    anvil_mir_vreg_t uses[] = {a};
    return def != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(mir, op, def, uses, 1);
}

static bool copy(anvil_mir_func_t *mir, anvil_mir_vreg_t dst, anvil_mir_vreg_t src)
{
    return op1(mir, ANVIL_MIR_OP_COPY, dst, src);
}

static anvil_mir_vreg_t imm(anvil_mir_func_t *mir, int64_t value)
{
    anvil_mir_vreg_t vreg = word(mir, false);
    return vreg != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, vreg, value) ? vreg : ANVIL_MIR_NO_VREG;
}

bool anvil_wide_new(anvil_mir_func_t *mir, bool is_unsigned, anvil_wide_pair_t *out)
{
    out->hi = word(mir, !is_unsigned);
    out->lo = word(mir, false);
    return out->hi != ANVIL_MIR_NO_VREG && out->lo != ANVIL_MIR_NO_VREG;
}

bool anvil_wide_constant(anvil_mir_func_t *mir, int64_t value, bool is_unsigned, anvil_wide_pair_t *out)
{
    uint64_t bits = (uint64_t)value;
    return anvil_wide_new(mir, is_unsigned, out) &&
           anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->hi, (int32_t)(uint32_t)(bits >> 32)) &&
           anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->lo, (int32_t)(uint32_t)bits);
}

/* lo = a.lo +/- b.lo; hi = (a.hi +/- carry) +/- b.hi, the carry (borrow)
 * being the unsigned overflow of the low halves: the low halves' operation
 * and the compare its carry answers (a borrow's compare first), the
 * compare's extension, its add or subtract and then b.hi's, consecutive
 * (anvil_mir_isel_carry_chain: an add with carry where the target has it).
 * An add's carry is lo u< b.lo and a borrow's compare comes before the
 * subtract, so that a.lo (an accumulator) ends at the operation and lo can
 * take its register; the borrow is a.lo u< b.lo, or b.lo u> a.lo for a
 * constant minuend (`constant_minuend`: a negation), which then sits where
 * immediates go.  b.hi is not added when b was zero-extended; an add takes
 * that operand as b. */
static bool add_sub(anvil_mir_func_t *mir, bool subtract, anvil_wide_pair_t a, anvil_wide_origin_t a_origin, anvil_wide_pair_t b,
                    anvil_wide_origin_t b_origin, bool constant_minuend, bool is_unsigned, anvil_wide_pair_t *out)
{
    if (!subtract && a_origin == ANVIL_WIDE_ZEXT && b_origin != ANVIL_WIDE_ZEXT) {
        anvil_wide_pair_t swap = a;
        a = b;
        b = swap;
        b_origin = a_origin;
    }
    if (!anvil_wide_new(mir, is_unsigned, out))
        return false;
    anvil_mir_vreg_t carry = boolean(mir);
    anvil_mir_vreg_t carry_word = word(mir, false);
    anvil_mir_opcode_t op = subtract ? ANVIL_MIR_OP_SUB : ANVIL_MIR_OP_ADD;
    bool borrow_ok = !subtract || (constant_minuend ? op2(mir, ANVIL_MIR_OP_CMP_UGT, carry, b.lo, a.lo) : op2(mir, ANVIL_MIR_OP_CMP_ULT, carry, a.lo, b.lo));
    bool low_ok = borrow_ok && op2(mir, op, out->lo, a.lo, b.lo) && (subtract || op2(mir, ANVIL_MIR_OP_CMP_ULT, carry, out->lo, b.lo));
    if (!low_ok || !op1(mir, ANVIL_MIR_OP_ZEXT, carry_word, carry))
        return false;
    if (b_origin == ANVIL_WIDE_ZEXT)
        return op2(mir, op, out->hi, a.hi, carry_word);
    anvil_mir_vreg_t partial = word(mir, false);
    return op2(mir, op, partial, a.hi, carry_word) && op2(mir, op, out->hi, partial, b.hi);
}

bool anvil_wide_add_sub(anvil_mir_func_t *mir, bool subtract, anvil_wide_pair_t a, anvil_wide_origin_t a_origin, anvil_wide_pair_t b,
                        anvil_wide_origin_t b_origin, bool is_unsigned, anvil_wide_pair_t *out)
{
    return add_sub(mir, subtract, a, a_origin, b, b_origin, false, is_unsigned, out);
}

static const char *binary_helper(const anvil_runtime_helpers_t *helpers, anvil_op_t op)
{
    switch (op) {
    case ANVIL_OP_MUL: return helpers->mul64;
    case ANVIL_OP_SDIV: return helpers->sdiv64;
    case ANVIL_OP_UDIV: return helpers->udiv64;
    case ANVIL_OP_SMOD: return helpers->smod64;
    case ANVIL_OP_UMOD: return helpers->umod64;
    default: return NULL;
    }
}

bool anvil_wide_binary(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_op_t op,
                       anvil_wide_pair_t a, anvil_wide_pair_t b, bool is_unsigned, anvil_wide_pair_t *out)
{
    if (op == ANVIL_OP_ADD || op == ANVIL_OP_SUB)
        return anvil_wide_add_sub(mir, op == ANVIL_OP_SUB, a, ANVIL_WIDE_FULL, b, ANVIL_WIDE_FULL, is_unsigned, out);
    if (!anvil_wide_new(mir, is_unsigned, out))
        return false;
    switch (op) {
    case ANVIL_OP_AND:
    case ANVIL_OP_OR:
    case ANVIL_OP_XOR: {
        anvil_mir_opcode_t mop = op == ANVIL_OP_AND ? ANVIL_MIR_OP_AND : op == ANVIL_OP_OR ? ANVIL_MIR_OP_OR : ANVIL_MIR_OP_XOR;
        return op2(mir, mop, out->hi, a.hi, b.hi) && op2(mir, mop, out->lo, a.lo, b.lo);
    }
    default: {
        const char *helper = target ? binary_helper(target->helpers, op) : NULL;
        anvil_wide_pair_t args[] = {a, b};
        return helper && target->call_helper(target->ctx, helper, args, 2, *out);
    }
    }
}

bool anvil_wide_multiply(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_wide_pair_t a, anvil_wide_origin_t a_origin,
                         anvil_wide_pair_t b, anvil_wide_origin_t b_origin, bool multiply_high, bool is_unsigned, anvil_wide_pair_t *out)
{
    if (!multiply_high)
        return anvil_wide_binary(mir, target, ANVIL_OP_MUL, a, b, is_unsigned, out);
    if (!anvil_wide_new(mir, is_unsigned, out) || !op2(mir, ANVIL_MIR_OP_MUL, out->lo, a.lo, b.lo))
        return false;
    anvil_mir_vreg_t factors[] = {a.lo, b.lo};
    if (a_origin == b_origin && a_origin != ANVIL_WIDE_FULL)
        return anvil_mir_add_scalar(mir, a_origin == ANVIL_WIDE_SEXT ? ANVIL_OP_SMULH : ANVIL_OP_UMULH, out->hi, factors, 2, 32);
    anvil_mir_vreg_t high = word(mir, false);
    if (high == ANVIL_MIR_NO_VREG || !anvil_mir_add_scalar(mir, ANVIL_OP_UMULH, high, factors, 2, 32))
        return false;
    /* The cross terms' low words, each over a high half not known zero. */
    const anvil_wide_pair_t *low_side[] = {&a, &b}, *high_side[] = {&b, &a};
    anvil_wide_origin_t high_origin[] = {b_origin, a_origin};
    for (size_t term = 0; term < 2; term++) {
        if (high_origin[term] == ANVIL_WIDE_ZEXT)
            continue;
        anvil_mir_vreg_t cross = word(mir, false), sum = word(mir, false);
        if (!op2(mir, ANVIL_MIR_OP_MUL, cross, low_side[term]->lo, high_side[term]->hi) || !op2(mir, ANVIL_MIR_OP_ADD, sum, high, cross))
            return false;
        high = sum;
    }
    return copy(mir, out->hi, high);
}

/* `def` = `value` shifted by a constant amount 1..31. */
static bool shift_into(anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_mir_vreg_t def, anvil_mir_vreg_t value, int64_t amount)
{
    anvil_mir_vreg_t count = imm(mir, amount);
    return count != ANVIL_MIR_NO_VREG && op2(mir, op, def, value, count);
}

/* Shift of one half by a constant amount 1..31. */
static anvil_mir_vreg_t shift_word(anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_mir_vreg_t value, int64_t amount, bool is_signed)
{
    anvil_mir_vreg_t result = word(mir, is_signed);
    return result != ANVIL_MIR_NO_VREG && shift_into(mir, op, result, value, amount) ? result : ANVIL_MIR_NO_VREG;
}

/* A shift of a pair whose high half is zero (ZEXT) or its low half's sign
 * (SEXT) reads the low half alone: x << n takes its high word from
 * x.lo >> (32 - n) (arithmetically for SEXT), a logical or arithmetic
 * shift right of a ZEXT pair has a zero high word, and an arithmetic one
 * of a SEXT pair keeps it, its low word x.lo >> n arithmetically. */
static bool shift_extended(anvil_mir_func_t *mir, anvil_op_t op, anvil_wide_pair_t a, anvil_wide_origin_t origin, int64_t n, anvil_wide_pair_t *out)
{
    bool sign = origin == ANVIL_WIDE_SEXT;
    if (op == ANVIL_OP_SHL)
        return shift_into(mir, ANVIL_MIR_OP_SHL, out->lo, a.lo, n) && shift_into(mir, sign ? ANVIL_MIR_OP_SAR : ANVIL_MIR_OP_SHR, out->hi, a.lo, 32 - n);
    if (!sign && n >= 32)
        return anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->lo, 0) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->hi, 0);
    if (!sign)
        return shift_into(mir, ANVIL_MIR_OP_SHR, out->lo, a.lo, n) && anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->hi, 0);
    if (n >= 32)
        return copy(mir, out->lo, a.hi) && copy(mir, out->hi, a.hi);
    return shift_into(mir, ANVIL_MIR_OP_SAR, out->lo, a.lo, n) && copy(mir, out->hi, a.hi);
}

static bool shift_known(anvil_mir_func_t *mir, anvil_op_t op, anvil_wide_pair_t a, anvil_wide_origin_t origin, int64_t n, anvil_wide_pair_t *out)
{
    if (n == 0)
        return copy(mir, out->hi, a.hi) && copy(mir, out->lo, a.lo);
    bool reads_low_half = op == ANVIL_OP_SHL ? n < 32 : op == ANVIL_OP_SAR || origin == ANVIL_WIDE_ZEXT;
    if (origin != ANVIL_WIDE_FULL && reads_low_half)
        return shift_extended(mir, op, a, origin, n, out);

    if (op == ANVIL_OP_SHL) {
        if (n >= 32) {
            anvil_mir_vreg_t moved = n == 32 ? a.lo : shift_word(mir, ANVIL_MIR_OP_SHL, a.lo, n - 32, false);
            return moved != ANVIL_MIR_NO_VREG && copy(mir, out->hi, moved) &&
                   anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->lo, 0);
        }
        anvil_mir_vreg_t high = shift_word(mir, ANVIL_MIR_OP_SHL, a.hi, n, false);
        anvil_mir_vreg_t spill = shift_word(mir, ANVIL_MIR_OP_SHR, a.lo, 32 - n, false);
        anvil_mir_vreg_t low = shift_word(mir, ANVIL_MIR_OP_SHL, a.lo, n, false);
        return high != ANVIL_MIR_NO_VREG && spill != ANVIL_MIR_NO_VREG && low != ANVIL_MIR_NO_VREG &&
               op2(mir, ANVIL_MIR_OP_OR, out->hi, high, spill) && copy(mir, out->lo, low);
    }

    /* SHR / SAR: the high half shifts in zeros or copies of its sign. */
    bool arithmetic = op == ANVIL_OP_SAR;
    anvil_mir_opcode_t hi_op = arithmetic ? ANVIL_MIR_OP_SAR : ANVIL_MIR_OP_SHR;
    if (n >= 32) {
        anvil_mir_vreg_t moved = n == 32 ? a.hi : shift_word(mir, hi_op, a.hi, n - 32, arithmetic);
        if (moved == ANVIL_MIR_NO_VREG || !copy(mir, out->lo, moved))
            return false;
        if (!arithmetic)
            return anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->hi, 0);
        anvil_mir_vreg_t sign = shift_word(mir, ANVIL_MIR_OP_SAR, a.hi, 31, true);
        return sign != ANVIL_MIR_NO_VREG && copy(mir, out->hi, sign);
    }
    anvil_mir_vreg_t low = shift_word(mir, ANVIL_MIR_OP_SHR, a.lo, n, false);
    anvil_mir_vreg_t spill = shift_word(mir, ANVIL_MIR_OP_SHL, a.hi, 32 - n, false);
    anvil_mir_vreg_t high = shift_word(mir, hi_op, a.hi, n, arithmetic);
    return low != ANVIL_MIR_NO_VREG && spill != ANVIL_MIR_NO_VREG && high != ANVIL_MIR_NO_VREG &&
           op2(mir, ANVIL_MIR_OP_OR, out->lo, low, spill) && copy(mir, out->hi, high);
}

bool anvil_wide_shift(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_op_t op, anvil_wide_pair_t a, anvil_wide_origin_t a_origin,
                      anvil_mir_vreg_t count, bool count_known, int64_t known_count, bool is_unsigned, anvil_wide_pair_t *out)
{
    if (op != ANVIL_OP_SHL && op != ANVIL_OP_SHR && op != ANVIL_OP_SAR)
        return false;
    if (!anvil_wide_new(mir, is_unsigned, out))
        return false;
    if (count_known && known_count >= 0 && known_count < 64)
        return shift_known(mir, op, a, a_origin, known_count, out);

    if (!target || count == ANVIL_MIR_NO_VREG)
        return false;
    const char *helper = op == ANVIL_OP_SHL ? target->helpers->shl64 : op == ANVIL_OP_SHR ? target->helpers->lshr64 : target->helpers->ashr64;
    anvil_wide_pair_t args[] = {a, {ANVIL_MIR_NO_VREG, count}};
    return target->call_helper(target->ctx, helper, args, 2, *out);
}

bool anvil_wide_neg(anvil_mir_func_t *mir, anvil_wide_pair_t a, bool is_unsigned, anvil_wide_pair_t *out)
{
    anvil_wide_pair_t zero;
    return anvil_wide_constant(mir, 0, is_unsigned, &zero) &&
           add_sub(mir, true, zero, ANVIL_WIDE_ZEXT, a, ANVIL_WIDE_FULL, true, is_unsigned, out);
}

bool anvil_wide_not(anvil_mir_func_t *mir, anvil_wide_pair_t a, bool is_unsigned, anvil_wide_pair_t *out)
{
    return anvil_wide_new(mir, is_unsigned, out) && op1(mir, ANVIL_MIR_OP_NOT, out->hi, a.hi) &&
           op1(mir, ANVIL_MIR_OP_NOT, out->lo, a.lo);
}

/* An ordering compare of pairs decided by the high words (strictly, in the
 * compare's signedness), or where they are equal by the low words (always
 * unsigned, equality included as the compare includes it). */
static bool ordering_relations(anvil_mir_opcode_t op, anvil_mir_opcode_t *hi_rel, anvil_mir_opcode_t *lo_rel)
{
    bool unsigned_cmp = anvil_mir_op_is_unsigned_compare(op);
    bool less = op == ANVIL_MIR_OP_CMP_LT || op == ANVIL_MIR_OP_CMP_LE || op == ANVIL_MIR_OP_CMP_ULT || op == ANVIL_MIR_OP_CMP_ULE;
    bool equal_ok = op == ANVIL_MIR_OP_CMP_LE || op == ANVIL_MIR_OP_CMP_GE || op == ANVIL_MIR_OP_CMP_ULE || op == ANVIL_MIR_OP_CMP_UGE;
    if (!less && op != ANVIL_MIR_OP_CMP_GT && op != ANVIL_MIR_OP_CMP_GE && op != ANVIL_MIR_OP_CMP_UGT && op != ANVIL_MIR_OP_CMP_UGE)
        return false;
    *hi_rel = anvil_mir_isel_compare_in_order(less ? ANVIL_MIR_OP_CMP_LT : ANVIL_MIR_OP_CMP_GT, unsigned_cmp);
    *lo_rel = anvil_mir_isel_compare_in_order(less ? (equal_ok ? ANVIL_MIR_OP_CMP_LE : ANVIL_MIR_OP_CMP_LT) : (equal_ok ? ANVIL_MIR_OP_CMP_GE : ANVIL_MIR_OP_CMP_GT), true);
    return true;
}

size_t anvil_wide_compare_tests(anvil_mir_opcode_t op, anvil_wide_test_t tests[3])
{
    anvil_mir_opcode_t hi_rel, lo_rel;
    if (op == ANVIL_MIR_OP_CMP_EQ || op == ANVIL_MIR_OP_CMP_NE) {
        bool equal = op == ANVIL_MIR_OP_CMP_EQ;
        tests[0] = (anvil_wide_test_t){ANVIL_MIR_OP_CMP_NE, true, equal ? ANVIL_WIDE_FALSE : ANVIL_WIDE_TRUE, 1};
        tests[1] = (anvil_wide_test_t){op, false, ANVIL_WIDE_TRUE, ANVIL_WIDE_FALSE};
        return 2;
    }
    if (!ordering_relations(op, &hi_rel, &lo_rel))
        return 0;
    /* Equal high words, the usual case, reach the low words' test next. */
    tests[0] = (anvil_wide_test_t){ANVIL_MIR_OP_CMP_NE, true, 2, 1};
    tests[1] = (anvil_wide_test_t){lo_rel, false, ANVIL_WIDE_TRUE, ANVIL_WIDE_FALSE};
    tests[2] = (anvil_wide_test_t){hi_rel, true, ANVIL_WIDE_TRUE, ANVIL_WIDE_FALSE};
    return 3;
}

bool anvil_wide_compare(anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_wide_pair_t a, anvil_wide_pair_t b,
                        anvil_mir_vreg_t result)
{
    if (op == ANVIL_MIR_OP_CMP_EQ || op == ANVIL_MIR_OP_CMP_NE) {
        anvil_mir_vreg_t hi = boolean(mir), lo = boolean(mir);
        anvil_mir_opcode_t join = op == ANVIL_MIR_OP_CMP_EQ ? ANVIL_MIR_OP_AND : ANVIL_MIR_OP_OR;
        return op2(mir, op, hi, a.hi, b.hi) && op2(mir, op, lo, a.lo, b.lo) && op2(mir, join, result, hi, lo);
    }

    /* (a.hi REL b.hi) || (a.hi == b.hi && a.lo REL' b.lo). */
    anvil_mir_opcode_t hi_rel, lo_rel;
    if (!ordering_relations(op, &hi_rel, &lo_rel))
        return false;
    anvil_mir_vreg_t hi_cmp = boolean(mir), hi_eq = boolean(mir), lo_cmp = boolean(mir), eq_and_lo = boolean(mir);
    return op2(mir, hi_rel, hi_cmp, a.hi, b.hi) && op2(mir, ANVIL_MIR_OP_CMP_EQ, hi_eq, a.hi, b.hi) &&
           op2(mir, lo_rel, lo_cmp, a.lo, b.lo) && op2(mir, ANVIL_MIR_OP_AND, eq_and_lo, hi_eq, lo_cmp) &&
           op2(mir, ANVIL_MIR_OP_OR, result, hi_cmp, eq_and_lo);
}

bool anvil_wide_extend(anvil_mir_func_t *mir, anvil_mir_vreg_t src, bool sign_extend, bool is_unsigned,
                       anvil_wide_pair_t *out)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, src);
    if (!info || info->reg_class != ANVIL_MIR_REG_GPR || info->size_bits > 32)
        return false;
    /* Read before adding vregs (the array may move). */
    uint16_t bits = info->size_bits;
    if (!anvil_wide_new(mir, is_unsigned, out))
        return false;

    /* Widen to 32 bits first, then derive the high half. */
    bool ok = bits == 32 ? copy(mir, out->lo, src)
                         : op1(mir, sign_extend ? ANVIL_MIR_OP_SEXT : ANVIL_MIR_OP_ZEXT, out->lo, src);
    if (!ok)
        return false;
    if (!sign_extend)
        return anvil_mir_add_instr_imm(mir, ANVIL_MIR_OP_MOV, out->hi, 0);
    anvil_mir_vreg_t sign = shift_word(mir, ANVIL_MIR_OP_SAR, out->lo, 31, true);
    return sign != ANVIL_MIR_NO_VREG && copy(mir, out->hi, sign);
}

anvil_mir_vreg_t anvil_wide_truncate(anvil_mir_func_t *mir, anvil_wide_pair_t a, uint16_t bits, bool is_signed)
{
    anvil_mir_vreg_t result = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_GPR, bits, is_signed);
    bool ok = bits == 32 ? copy(mir, result, a.lo) : op1(mir, ANVIL_MIR_OP_TRUNC, result, a.lo);
    return ok ? result : ANVIL_MIR_NO_VREG;
}

bool anvil_wide_to_fp(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_wide_pair_t a,
                      bool is_unsigned, uint16_t fp_bits, anvil_mir_vreg_t *out)
{
    if (!target)
        return false;
    const char *helper = anvil_runtime_int_to_fp(target->helpers, is_unsigned, true, fp_bits != 32);
    *out = anvil_mir_add_vreg_typed(mir, ANVIL_MIR_REG_FPR, fp_bits, false);
    anvil_wide_pair_t result = {ANVIL_MIR_NO_VREG, *out};
    return *out != ANVIL_MIR_NO_VREG && target->call_helper(target->ctx, helper, &a, 1, result);
}

bool anvil_wide_from_fp(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_mir_vreg_t src,
                        bool is_unsigned, anvil_wide_pair_t *out)
{
    const anvil_mir_vreg_info_t *info = anvil_mir_get_vreg_info(mir, src);
    if (!info || info->reg_class != ANVIL_MIR_REG_FPR)
        return false;
    if (!target)
        return false;
    const char *helper = anvil_runtime_fp_to_int(target->helpers, is_unsigned, true, info->size_bits != 32);
    anvil_wide_pair_t arg = {ANVIL_MIR_NO_VREG, src};
    return anvil_wide_new(mir, is_unsigned, out) && target->call_helper(target->ctx, helper, &arg, 1, *out);
}
