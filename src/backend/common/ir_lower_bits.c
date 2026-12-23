/* CTPOP, CTLZ, CTTZ and BSWAP on single values, for every back end
 * (ir_lower.h).  A width the target's table prices in the scalar shape is
 * one MIR SCALAR instruction where that is the cheapest route; otherwise
 * it is built from the forms the target has: a count of a narrow integer from its 32-bit zero extension, a
 * 64-bit value on a word-pair target from its words, a trailing count
 * from the population or leading count of the zeros below the lowest one
 * bit or by a de Bruijn lookup, a 32-bit leading count from a 64-bit one,
 * a 64-bit byte swap from the 32-bit ones of its halves, each where it is
 * the cheapest (anvil_bit_route, the target's form among them).  What
 * remains is the generic sequence
 * (population count by the SWAR sum and a multiply, leading count as the
 * population of the complement of the value with every bit below its
 * highest one set, byte swap by exchanging halves, then bytes), all
 * defined for zero, whose counts are its width.
 *
 * A BSWAP whose operand is a load nothing else reads, or whose result
 * only a store writes, folds into the access where the table prices it in
 * the LOAD or STORE shape: a byte-reversed access (MIR byte_reversed). */
#include "ir_lower.h"

#include <string.h>

enum { PAIR_WORD_BITS = ANVIL_IR_PAIR_WORD_BYTES * 8 };

static bool priced(anvil_ir_lower_t *lower, anvil_op_t op, unsigned bits)
{
    return anvil_bit_form_priced(lower->func->owner_ctx, op, bits);
}

static anvil_bit_route_t route(anvil_ir_lower_t *lower, anvil_op_t op, unsigned bits)
{
    return anvil_bit_route(lower->func->owner_ctx, op, bits);
}

static anvil_mir_vreg_t new_word(anvil_ir_lower_t *lower, unsigned bits)
{
    return anvil_mir_add_vreg_typed(lower->mir, ANVIL_MIR_REG_GPR, (uint16_t)bits, false);
}

static anvil_mir_vreg_t constant(anvil_ir_lower_t *lower, unsigned bits, uint64_t value)
{
    anvil_mir_vreg_t def = new_word(lower, bits);
    return def != ANVIL_MIR_NO_VREG && anvil_mir_add_instr_imm(lower->mir, ANVIL_MIR_OP_MOV, def, (int64_t)value) ? def : ANVIL_MIR_NO_VREG;
}

static anvil_mir_vreg_t instr(anvil_ir_lower_t *lower, anvil_mir_opcode_t op, unsigned bits, anvil_mir_vreg_t a, anvil_mir_vreg_t b)
{
    if (a == ANVIL_MIR_NO_VREG || (op != ANVIL_MIR_OP_NOT && op != ANVIL_MIR_OP_NEG && op != ANVIL_MIR_OP_ZEXT && op != ANVIL_MIR_OP_TRUNC &&
                                   b == ANVIL_MIR_NO_VREG))
        return ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t def = new_word(lower, bits);
    anvil_mir_vreg_t uses[] = {a, b};
    size_t count = b == ANVIL_MIR_NO_VREG ? 1 : 2;
    return def != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(lower->mir, op, def, uses, count) ? def : ANVIL_MIR_NO_VREG;
}

static anvil_mir_vreg_t with_constant(anvil_ir_lower_t *lower, anvil_mir_opcode_t op, unsigned bits, anvil_mir_vreg_t a, uint64_t value)
{
    return a == ANVIL_MIR_NO_VREG ? ANVIL_MIR_NO_VREG : instr(lower, op, bits, a, constant(lower, bits, value));
}

/* The target's form of `op`; a count without its zero case where
 * `nonzero` (a zero operand's count is never read). */
static bool scalar_into(anvil_ir_lower_t *lower, anvil_op_t op, unsigned bits, anvil_mir_vreg_t def, anvil_mir_vreg_t value, bool nonzero)
{
    anvil_mir_vreg_t uses[] = {value};
    return value != ANVIL_MIR_NO_VREG && def != ANVIL_MIR_NO_VREG && anvil_mir_add_scalar(lower->mir, op, def, uses, 1, bits) &&
           (!nonzero || anvil_mir_set_instr_no_zero_case(lower->mir, anvil_mir_num_instrs(lower->mir) - 1, true));
}

static anvil_mir_vreg_t scalar(anvil_ir_lower_t *lower, anvil_op_t op, unsigned bits, anvil_mir_vreg_t value, bool nonzero)
{
    anvil_mir_vreg_t def = value != ANVIL_MIR_NO_VREG ? new_word(lower, bits) : ANVIL_MIR_NO_VREG;
    return scalar_into(lower, op, bits, def, value, nonzero) ? def : ANVIL_MIR_NO_VREG;
}

static anvil_mir_vreg_t population(anvil_ir_lower_t *lower, anvil_mir_vreg_t x, unsigned bits)
{
    if (route(lower, ANVIL_OP_CTPOP, bits) == ANVIL_BIT_ROUTE_PRICED)
        return scalar(lower, ANVIL_OP_CTPOP, bits, x, false);
    /* Pairs, nibbles, then bytes hold their counts; the multiply sums the
     * bytes into the top one. */
    anvil_mir_vreg_t one = constant(lower, bits, 1), two = constant(lower, bits, 2), four = constant(lower, bits, 4);
    anvil_mir_vreg_t pairs = with_constant(lower, ANVIL_MIR_OP_AND, bits, instr(lower, ANVIL_MIR_OP_SHR, bits, x, one), anvil_repeated_pattern(0x5, 4, bits));
    anvil_mir_vreg_t counted = instr(lower, ANVIL_MIR_OP_SUB, bits, x, pairs);
    anvil_mir_vreg_t mask = constant(lower, bits, anvil_repeated_pattern(0x3, 4, bits));
    anvil_mir_vreg_t low = instr(lower, ANVIL_MIR_OP_AND, bits, counted, mask);
    anvil_mir_vreg_t high = instr(lower, ANVIL_MIR_OP_AND, bits, instr(lower, ANVIL_MIR_OP_SHR, bits, counted, two), mask);
    anvil_mir_vreg_t nibbles = instr(lower, ANVIL_MIR_OP_ADD, bits, low, high);
    anvil_mir_vreg_t bytes = with_constant(lower, ANVIL_MIR_OP_AND, bits, instr(lower, ANVIL_MIR_OP_ADD, bits, nibbles,
                                                                               instr(lower, ANVIL_MIR_OP_SHR, bits, nibbles, four)),
                                           anvil_repeated_pattern(0x0f, 8, bits));
    anvil_mir_vreg_t summed = with_constant(lower, ANVIL_MIR_OP_MUL, bits, bytes, anvil_repeated_pattern(0x01, 8, bits));
    return with_constant(lower, ANVIL_MIR_OP_SHR, bits, summed, bits - 8);
}

/* The leading zeros of x at `bits`, less `less` (those a narrow value's
 * extension adds); `nonzero` as for scalar(). */
static anvil_mir_vreg_t leading(anvil_ir_lower_t *lower, anvil_mir_vreg_t x, unsigned bits, unsigned less, bool nonzero)
{
    anvil_bit_route_t how = route(lower, ANVIL_OP_CTLZ, bits);
    anvil_mir_vreg_t count;
    if (how == ANVIL_BIT_ROUTE_WIDER) {
        /* The zero extension's count less every zero it adds, in one
         * subtraction. */
        anvil_mir_vreg_t wide = scalar(lower, ANVIL_OP_CTLZ, 64, instr(lower, ANVIL_MIR_OP_ZEXT, 64, x, ANVIL_MIR_NO_VREG), nonzero);
        return with_constant(lower, ANVIL_MIR_OP_SUB, bits, instr(lower, ANVIL_MIR_OP_TRUNC, bits, wide, ANVIL_MIR_NO_VREG), 64 - bits + less);
    }
    if (how == ANVIL_BIT_ROUTE_PRICED) {
        count = scalar(lower, ANVIL_OP_CTLZ, bits, x, nonzero);
    } else {
        /* Every bit below the highest one set: its complement's ones are
         * the leading zeros. */
        anvil_mir_vreg_t smeared = x;
        for (unsigned shift = 1; shift < bits; shift *= 2)
            smeared = instr(lower, ANVIL_MIR_OP_OR, bits, smeared, with_constant(lower, ANVIL_MIR_OP_SHR, bits, smeared, shift));
        count = population(lower, instr(lower, ANVIL_MIR_OP_NOT, bits, smeared, ANVIL_MIR_NO_VREG), bits);
    }
    return less ? with_constant(lower, ANVIL_MIR_OP_SUB, bits, count, less) : count;
}

uint64_t anvil_ir_trailing_table(unsigned bits, char table[ANVIL_IR_TRAILING_TABLE_BYTES], unsigned *shift)
{
    /* De Bruijn sequences whose top log2(bits) bits are zero: 1 indexes
     * entry 0, as 0 does. */
    uint64_t multiplier = bits == 64 ? UINT64_C(0x03F79D71B4CB0A89) : UINT64_C(0x077CB531);
    *shift = bits - (anvil_bit_length(bits) - 1);
    for (unsigned count = 0; count < bits; count++)
        table[((multiplier << count) & anvil_opt_width_mask(bits)) >> *shift] = (char)(count + 1);
    table[bits] = '\0';
    return multiplier;
}

/* The label of `value` among the function's string literals, added when
 * none holds it yet. */
static bool function_literal(anvil_mir_func_t *mir, const char *value, const char **label)
{
    anvil_mir_string_literal_info_t info;
    for (size_t at = 0; at < anvil_mir_num_string_literals(mir); at++) {
        if (anvil_mir_get_string_literal_info(mir, at, &info) && strcmp(info.value, value) == 0) {
            *label = info.label;
            return true;
        }
    }
    return anvil_mir_add_string_literal(mir, value, label) >= 0;
}

/* The trailing count of x by its de Bruijn lookup: (x & -x) times the
 * sequence leaves the lowest one bit's index in the top log2(bits) bits,
 * which index the function's literal of the counts plus one, one per
 * width however many counts read it (a string literal: no count byte may
 * be its terminating zero).  A zero operand indexes entry 0, the count of
 * 1; where it may be one, the width is added to that 0 under
 * (x & -x) - 1, all ones only then. */
static anvil_mir_vreg_t table_trailing(anvil_ir_lower_t *lower, anvil_mir_vreg_t x, unsigned bits, bool nonzero)
{
    char table[ANVIL_IR_TRAILING_TABLE_BYTES];
    unsigned shift;
    uint64_t multiplier = anvil_ir_trailing_table(bits, table, &shift);
    const char *label = NULL;
    anvil_mir_vreg_t lowest = instr(lower, ANVIL_MIR_OP_AND, bits, x, instr(lower, ANVIL_MIR_OP_NEG, bits, x, ANVIL_MIR_NO_VREG));
    anvil_mir_vreg_t index = with_constant(lower, ANVIL_MIR_OP_SHR, bits, with_constant(lower, ANVIL_MIR_OP_MUL, bits, lowest, multiplier), shift);
    anvil_mir_vreg_t base = index != ANVIL_MIR_NO_VREG && function_literal(lower->mir, table, &label)
                                ? anvil_ir_symbol_address(lower, label, NULL)
                                : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t offset = base != ANVIL_MIR_NO_VREG ? anvil_ir_resize(lower, index, (uint16_t)lower->pointer_bits) : ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t address = instr(lower, ANVIL_MIR_OP_ADD, lower->pointer_bits, base, offset);
    anvil_mir_vreg_t entry = address != ANVIL_MIR_NO_VREG ? new_word(lower, 8) : ANVIL_MIR_NO_VREG;
    if (entry == ANVIL_MIR_NO_VREG || !anvil_ir_add_access(lower, ANVIL_MIR_OP_LOAD, entry, &address, 1, 0))
        return ANVIL_MIR_NO_VREG;
    anvil_mir_vreg_t count = with_constant(lower, ANVIL_MIR_OP_SUB, bits, anvil_ir_resize(lower, entry, (uint16_t)bits), 1);
    if (nonzero)
        return count;
    anvil_mir_vreg_t empty = with_constant(lower, ANVIL_MIR_OP_SAR, bits, with_constant(lower, ANVIL_MIR_OP_SUB, bits, lowest, 1), bits - 1);
    return instr(lower, ANVIL_MIR_OP_ADD, bits, count, with_constant(lower, ANVIL_MIR_OP_AND, bits, empty, bits));
}

static anvil_mir_vreg_t trailing(anvil_ir_lower_t *lower, anvil_mir_vreg_t x, unsigned bits, bool nonzero)
{
    anvil_bit_route_t how = route(lower, ANVIL_OP_CTTZ, bits);
    if (how == ANVIL_BIT_ROUTE_PRICED)
        return scalar(lower, ANVIL_OP_CTTZ, bits, x, nonzero);
    if (how == ANVIL_BIT_ROUTE_TABLE)
        return table_trailing(lower, x, bits, nonzero);
    if (how == ANVIL_BIT_ROUTE_LEADING && nonzero) {
        /* x & -x keeps the lowest one alone: its index is bits - 1 less
         * its leading zeros. */
        anvil_mir_vreg_t lowest = instr(lower, ANVIL_MIR_OP_AND, bits, x, instr(lower, ANVIL_MIR_OP_NEG, bits, x, ANVIL_MIR_NO_VREG));
        return instr(lower, ANVIL_MIR_OP_SUB, bits, constant(lower, bits, bits - 1), leading(lower, lowest, bits, 0, true));
    }
    /* ~x & (x - 1): ones exactly where x has its trailing zeros. */
    anvil_mir_vreg_t below = instr(lower, ANVIL_MIR_OP_AND, bits, instr(lower, ANVIL_MIR_OP_NOT, bits, x, ANVIL_MIR_NO_VREG),
                                   with_constant(lower, ANVIL_MIR_OP_SUB, bits, x, 1));
    if (how == ANVIL_BIT_ROUTE_POPULATION)
        return population(lower, below, bits);
    return instr(lower, ANVIL_MIR_OP_SUB, bits, constant(lower, bits, bits), leading(lower, below, bits, 0, false));
}

/* x rotated left by `count` (a rotate where the target has one). */
static anvil_mir_vreg_t rotated(anvil_ir_lower_t *lower, anvil_mir_vreg_t x, unsigned bits, unsigned count)
{
    if (priced(lower, ANVIL_OP_ROTL, bits)) {
        anvil_mir_vreg_t amount = constant(lower, bits, count);
        anvil_mir_vreg_t def = x != ANVIL_MIR_NO_VREG && amount != ANVIL_MIR_NO_VREG ? new_word(lower, bits) : ANVIL_MIR_NO_VREG;
        anvil_mir_vreg_t uses[] = {x, amount};
        return def != ANVIL_MIR_NO_VREG && anvil_mir_add_scalar(lower->mir, ANVIL_OP_ROTL, def, uses, 2, bits) ? def : ANVIL_MIR_NO_VREG;
    }
    return instr(lower, ANVIL_MIR_OP_OR, bits, with_constant(lower, ANVIL_MIR_OP_SHL, bits, x, count),
                 with_constant(lower, ANVIL_MIR_OP_SHR, bits, x, bits - count));
}

static anvil_mir_vreg_t reversed(anvil_ir_lower_t *lower, anvil_mir_vreg_t x, unsigned bits)
{
    anvil_bit_route_t how = route(lower, ANVIL_OP_BSWAP, bits);
    if (how == ANVIL_BIT_ROUTE_PRICED)
        return scalar(lower, ANVIL_OP_BSWAP, bits, x, false);
    if (how == ANVIL_BIT_ROUTE_HALVES) {
        anvil_mir_vreg_t low = reversed(lower, instr(lower, ANVIL_MIR_OP_TRUNC, 32, x, ANVIL_MIR_NO_VREG), 32);
        anvil_mir_vreg_t high = reversed(lower, instr(lower, ANVIL_MIR_OP_TRUNC, 32, with_constant(lower, ANVIL_MIR_OP_SHR, 64, x, 32), ANVIL_MIR_NO_VREG), 32);
        return instr(lower, ANVIL_MIR_OP_OR, 64, with_constant(lower, ANVIL_MIR_OP_SHL, 64, instr(lower, ANVIL_MIR_OP_ZEXT, 64, low, ANVIL_MIR_NO_VREG), 32),
                     instr(lower, ANVIL_MIR_OP_ZEXT, 64, high, ANVIL_MIR_NO_VREG));
    }
    /* The halves exchanged, then each half's halves, down to bytes. */
    anvil_mir_vreg_t value = rotated(lower, x, bits, bits / 2);
    for (unsigned width = bits / 4; width >= 8; width /= 2) {
        anvil_mir_vreg_t mask = constant(lower, bits, anvil_repeated_pattern(anvil_opt_width_mask(width), 2 * width, bits));
        anvil_mir_vreg_t shift = constant(lower, bits, width);
        anvil_mir_vreg_t up = instr(lower, ANVIL_MIR_OP_SHL, bits, instr(lower, ANVIL_MIR_OP_AND, bits, value, mask), shift);
        anvil_mir_vreg_t down = instr(lower, ANVIL_MIR_OP_AND, bits, instr(lower, ANVIL_MIR_OP_SHR, bits, value, shift), mask);
        value = instr(lower, ANVIL_MIR_OP_OR, bits, up, down);
    }
    return value;
}

static anvil_mir_vreg_t word_operation(anvil_ir_lower_t *lower, anvil_op_t op, anvil_mir_vreg_t x, unsigned bits, bool nonzero)
{
    switch (op) {
    case ANVIL_OP_CTPOP:
        return population(lower, x, bits);
    case ANVIL_OP_CTLZ:
        return leading(lower, x, bits, 0, nonzero);
    case ANVIL_OP_CTTZ:
        return trailing(lower, x, bits, nonzero);
    default:
        return reversed(lower, x, bits);
    }
}

/* A narrow integer's operation on its 32-bit zero extension. */
static anvil_mir_vreg_t narrow_operation(anvil_ir_lower_t *lower, anvil_op_t op, anvil_mir_vreg_t x, unsigned bits, bool nonzero)
{
    anvil_mir_vreg_t wide = instr(lower, ANVIL_MIR_OP_ZEXT, 32, x, ANVIL_MIR_NO_VREG);
    anvil_mir_vreg_t result;
    switch (op) {
    case ANVIL_OP_CTLZ:
        result = leading(lower, wide, 32, 32 - bits, nonzero);
        break;
    case ANVIL_OP_CTTZ:
        /* A one just above the value stops the count at its width (and
         * leaves no zero to count). */
        result = trailing(lower, with_constant(lower, ANVIL_MIR_OP_OR, 32, wide, UINT64_C(1) << bits), 32, true);
        break;
    case ANVIL_OP_BSWAP:
        result = with_constant(lower, ANVIL_MIR_OP_SHR, 32, reversed(lower, wide, 32), 32 - bits);
        break;
    default:
        result = population(lower, wide, 32);
        break;
    }
    return instr(lower, ANVIL_MIR_OP_TRUNC, bits, result, ANVIL_MIR_NO_VREG);
}

/* A leading or trailing count of a word pair: of its first word (high
 * for leading, low for trailing), plus the second's where the first is
 * all zeros.  For an operand never zero (`nonzero`), where the target
 * selects registers, a select between the first word's count and the
 * word size plus the second's, neither with a zero case.  Otherwise the
 * first count has the word size's bit set only for a zero word, which
 * masks the second count in; that one needs no zero case when the pair
 * is never zero. */
static anvil_mir_vreg_t pair_count(anvil_ir_lower_t *lower, const anvil_instr_t *bit, anvil_wide_pair_t pair, bool nonzero)
{
    bool lead = bit->op == ANVIL_OP_CTLZ;
    anvil_mir_vreg_t first_word = lead ? pair.hi : pair.lo, second_word = lead ? pair.lo : pair.hi;
    if (nonzero && (lower->select_classes & (1u << ANVIL_MIR_REG_GPR))) {
        anvil_mir_vreg_t first = word_operation(lower, bit->op, first_word, PAIR_WORD_BITS, true);
        anvil_mir_vreg_t second = with_constant(lower, ANVIL_MIR_OP_ADD, PAIR_WORD_BITS, word_operation(lower, bit->op, second_word, PAIR_WORD_BITS, true), PAIR_WORD_BITS);
        anvil_mir_vreg_t zero = constant(lower, PAIR_WORD_BITS, 0), test = anvil_ir_bool_vreg(lower);
        anvil_mir_vreg_t count = new_word(lower, PAIR_WORD_BITS);
        anvil_mir_vreg_t uses[] = {first_word, zero};
        if (first == ANVIL_MIR_NO_VREG || second == ANVIL_MIR_NO_VREG || zero == ANVIL_MIR_NO_VREG || test == ANVIL_MIR_NO_VREG || count == ANVIL_MIR_NO_VREG ||
            !anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_CMP_NE, test, uses, 2) ||
            !anvil_ir_select_words(lower, bit->parent, test, &first, &second, &count, 1))
            return ANVIL_MIR_NO_VREG;
        return count;
    }
    anvil_mir_vreg_t first = word_operation(lower, bit->op, first_word, PAIR_WORD_BITS, false);
    anvil_mir_vreg_t second = word_operation(lower, bit->op, second_word, PAIR_WORD_BITS, nonzero);
    anvil_mir_vreg_t empty = instr(lower, ANVIL_MIR_OP_NEG, PAIR_WORD_BITS,
                                   with_constant(lower, ANVIL_MIR_OP_SHR, PAIR_WORD_BITS, first, anvil_bit_length(PAIR_WORD_BITS) - 1), ANVIL_MIR_NO_VREG);
    return instr(lower, ANVIL_MIR_OP_ADD, PAIR_WORD_BITS, first, instr(lower, ANVIL_MIR_OP_AND, PAIR_WORD_BITS, second, empty));
}

/* An operation on a word pair: a byte swap exchanges the words' swaps, a
 * population count adds the words'. */
static bool pair_operation(anvil_ir_lower_t *lower, const anvil_instr_t *bit, anvil_mir_vreg_t defs[2])
{
    anvil_wide_pair_t pair;
    if (!anvil_ir_value_pair(lower, bit->operands[0], &pair))
        return false;
    anvil_mir_vreg_t high, low;
    switch (bit->op) {
    case ANVIL_OP_BSWAP:
        high = reversed(lower, pair.lo, PAIR_WORD_BITS);
        low = reversed(lower, pair.hi, PAIR_WORD_BITS);
        break;
    case ANVIL_OP_CTPOP:
        high = constant(lower, PAIR_WORD_BITS, 0);
        low = instr(lower, ANVIL_MIR_OP_ADD, PAIR_WORD_BITS, population(lower, pair.hi, PAIR_WORD_BITS), population(lower, pair.lo, PAIR_WORD_BITS));
        break;
    default:
        high = constant(lower, PAIR_WORD_BITS, 0);
        low = pair_count(lower, bit, pair, bit->operand_nonzero);
        break;
    }
    anvil_mir_vreg_t uses[2][1] = {{high}, {low}};
    return high != ANVIL_MIR_NO_VREG && low != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_COPY, defs[0], uses[0], 1) &&
           anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_COPY, defs[1], uses[1], 1);
}

bool anvil_ir_bit_instr(const anvil_instr_t *instr)
{
    return (instr->op == ANVIL_OP_CTPOP || instr->op == ANVIL_OP_CTLZ || instr->op == ANVIL_OP_CTTZ || instr->op == ANVIL_OP_BSWAP) &&
           instr->num_operands == 1 && instr->result && anvil_type_is_integer(instr->result->type);
}

bool anvil_ir_lower_bit_instr(anvil_ir_lower_t *lower, const anvil_instr_t *bit)
{
    /* Folded into the load of its operand, which recorded the result. */
    const anvil_lower_map_entry_t *fold = anvil_lower_map_find(&lower->reversed, bit);
    if (fold)
        return true;
    anvil_mir_vreg_t defs[2];
    size_t count;
    if (!anvil_ir_result_regs(lower, bit->result, defs, &count))
        return false;
    if (count == 2)
        return pair_operation(lower, bit, defs) && anvil_ir_record_regs(lower, bit->result, defs, count);
    anvil_mir_vreg_t value = anvil_ir_lower_value(lower, bit->operands[0]);
    unsigned bits = anvil_type_bit_width(bit->result->type);
    /* The instruction defines the value itself, so what its form leaves in
     * the register (a 32-bit write's zero upper half) stays known. */
    if (bits >= 32 && route(lower, bit->op, bits) == ANVIL_BIT_ROUTE_PRICED)
        return scalar_into(lower, bit->op, bits, defs[0], value, bit->operand_nonzero) && anvil_ir_record_regs(lower, bit->result, defs, count);
    anvil_mir_vreg_t result = bits < 32 ? narrow_operation(lower, bit->op, value, bits, bit->operand_nonzero)
                                        : word_operation(lower, bit->op, value, bits, bit->operand_nonzero);
    anvil_mir_vreg_t uses[] = {result};
    return result != ANVIL_MIR_NO_VREG && anvil_mir_add_instr(lower->mir, ANVIL_MIR_OP_COPY, defs[0], uses, 1) &&
           anvil_ir_record_regs(lower, bit->result, defs, count);
}

/* Whether `bswap` may become a byte-reversed `shape` access of its type. */
static bool reverses_access(anvil_ir_lower_t *lower, const anvil_instr_t *bswap, anvil_vector_shape_t shape)
{
    anvil_type_t *type = bswap->result->type;
    unsigned bits = anvil_type_bit_width(type);
    return (bits == 32 || bits == 64) && !anvil_ir_is_pair(lower, type) &&
           anvil_vector_shape_cost(lower->func->owner_ctx, ANVIL_OP_BSWAP, type, shape) != 0;
}

static bool count_reader(anvil_lower_map_t *readers, const anvil_value_t *value, const anvil_instr_t *reader)
{
    if (value->kind != ANVIL_VAL_INSTR || !value->data.instr)
        return true;
    const anvil_lower_map_entry_t *entry = anvil_lower_map_find(readers, value);
    return anvil_lower_map_put(readers, value, entry ? entry->first + 1 : 1, (int64_t)(uintptr_t)reader, false);
}

bool anvil_ir_plan_reversed_accesses(anvil_ir_lower_t *lower)
{
    bool any = false;
    for (anvil_block_t *block = lower->func->blocks; block && !any; block = block->next)
        for (anvil_instr_t *instr = block->first; instr && !any; instr = instr->next)
            any = instr->op == ANVIL_OP_BSWAP;
    if (!any)
        return true;
    anvil_lower_map_t readers = {0};
    bool ok = true;
    for (anvil_block_t *block = lower->func->blocks; block && ok; block = block->next)
        for (anvil_instr_t *instr = block->first; instr && ok; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands && ok; operand++)
                ok = !instr->operands[operand] || count_reader(&readers, instr->operands[operand], instr);
    for (anvil_block_t *block = lower->func->blocks; block && ok; block = block->next) {
        for (anvil_instr_t *bswap = block->first; bswap && ok; bswap = bswap->next) {
            if (bswap->op != ANVIL_OP_BSWAP || !anvil_ir_bit_instr(bswap))
                continue;
            const anvil_value_t *source = bswap->operands[0];
            const anvil_instr_t *load = source->kind == ANVIL_VAL_INSTR ? source->data.instr : NULL;
            const anvil_lower_map_entry_t *loaded = load ? anvil_lower_map_find(&readers, source) : NULL;
            /* The load reversed where it is: bswap is pure, so its result
             * may be ready that early. */
            if (load && load->op == ANVIL_OP_LOAD && loaded && loaded->first == 1 && !load->memory_access.is_volatile &&
                reverses_access(lower, bswap, ANVIL_VECTOR_SHAPE_LOAD)) {
                ok = anvil_lower_map_put(&lower->reversed, load, 0, (int64_t)(uintptr_t)bswap, false) &&
                     anvil_lower_map_put(&lower->reversed, bswap, 0, 0, false);
                continue;
            }
            const anvil_lower_map_entry_t *read = anvil_lower_map_find(&readers, bswap->result);
            const anvil_instr_t *store = read && read->first == 1 ? (const anvil_instr_t *)(uintptr_t)read->second : NULL;
            /* The store writes the operand reversed; the swap itself is
             * not computed. */
            if (store && store->op == ANVIL_OP_STORE && store->num_operands == 2 && store->operands[0] == bswap->result &&
                store->operands[1] != bswap->result && !store->memory_access.is_volatile && reverses_access(lower, bswap, ANVIL_VECTOR_SHAPE_STORE))
                ok = anvil_lower_map_put(&lower->reversed, store, 0, (int64_t)(uintptr_t)bswap, false) &&
                     anvil_lower_map_put(&lower->reversed, bswap, 0, 0, false);
        }
    }
    anvil_lower_map_destroy(&readers);
    return ok;
}

const anvil_instr_t *anvil_ir_reversed_access(const anvil_ir_lower_t *lower, const anvil_instr_t *access)
{
    const anvil_lower_map_entry_t *entry = anvil_lower_map_find(&lower->reversed, access);
    return entry && (access->op == ANVIL_OP_LOAD || access->op == ANVIL_OP_STORE) ? (const anvil_instr_t *)(uintptr_t)entry->second : NULL;
}
