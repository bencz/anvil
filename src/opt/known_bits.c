/* Monotone bit facts and unsigned bounds, propagated through sparse SSA uses. */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>

static anvil_known_bits_t constant_bits(uint64_t value, unsigned width)
{
    uint64_t mask = anvil_opt_width_mask(width);
    return (anvil_known_bits_t){ .zero = ~value & mask, .one = value & mask };
}

static anvil_known_bits_t operand_bits(const anvil_def_use_t *uses, const anvil_known_bits_t *facts, const anvil_value_t *value)
{
    if (!anvil_type_is_integer(value->type))
        return (anvil_known_bits_t){ 0 };
    if (value->kind == ANVIL_VAL_CONST_INT)
        return constant_bits(value->data.u, anvil_type_bit_width(value->type));

    size_t definition = anvil_def_use_definition(uses, value);
    return definition == SIZE_MAX ? (anvil_known_bits_t){ 0 } : facts[definition];
}

static unsigned possible_bit(anvil_known_bits_t bits, uint64_t bit)
{
    if (bits.zero & bit)
        return 1;
    if (bits.one & bit)
        return 2;

    return 3;
}

static anvil_known_bits_t add_bits(anvil_known_bits_t left, anvil_known_bits_t right, unsigned width, bool subtract)
{
    anvil_known_bits_t result = { 0 };
    unsigned carry = subtract ? 2 : 1;
    if (subtract)
        right = (anvil_known_bits_t){ .zero = right.one, .one = right.zero };

    for (unsigned position = 0; position < width; position++)
    {
        uint64_t bit = UINT64_C(1) << position;
        unsigned left_set = possible_bit(left, bit);
        unsigned right_set = possible_bit(right, bit);
        unsigned sums = 0;
        unsigned next_carry = 0;
        for (unsigned a = 0; a < 2; a++)
        {
            for (unsigned b = 0; b < 2; b++)
            {
                for (unsigned c = 0; c < 2; c++)
                {
                    if (!(left_set & (1u << a)) || !(right_set & (1u << b)) || !(carry & (1u << c)))
                        continue;

                    unsigned sum = a + b + c;
                    sums |= 1u << (sum & 1);
                    next_carry |= 1u << (sum >> 1);
                }
            }
        }

        if (sums == 1)
            result.zero |= bit;
        else if (sums == 2)
            result.one |= bit;

        carry = next_carry;
    }

    return result;
}

static anvil_known_bits_t compare_bits(anvil_op_t op, anvil_known_bits_t left, anvil_known_bits_t right, unsigned width, bool identical)
{
    if (op == ANVIL_OP_CMP_LT || op == ANVIL_OP_CMP_LE || op == ANVIL_OP_CMP_GT || op == ANVIL_OP_CMP_GE)
    {
        /* Flipping the sign bit maps signed order to unsigned order, including
         * ranges that contain both signs, without host signed overflow. */
        uint64_t sign = anvil_opt_sign_bit(width);
        left = (anvil_known_bits_t){ .zero = (left.zero & ~sign) | (left.one & sign), .one = (left.one & ~sign) | (left.zero & sign) };
        right = (anvil_known_bits_t){ .zero = (right.zero & ~sign) | (right.one & sign), .one = (right.one & ~sign) | (right.zero & sign) };
        switch (op)
        {
        case ANVIL_OP_CMP_LT:
            op = ANVIL_OP_CMP_ULT;
            break;
        case ANVIL_OP_CMP_LE:
            op = ANVIL_OP_CMP_ULE;
            break;
        case ANVIL_OP_CMP_GT:
            op = ANVIL_OP_CMP_UGT;
            break;
        case ANVIL_OP_CMP_GE:
            op = ANVIL_OP_CMP_UGE;
            break;
        default:
            break;
        }
    }

    uint64_t mask = anvil_opt_width_mask(width);
    uint64_t minimum_left = left.one;
    uint64_t maximum_left = ~left.zero & mask;
    uint64_t minimum_right = right.one;
    uint64_t maximum_right = ~right.zero & mask;
    if (op == ANVIL_OP_CMP_EQ || op == ANVIL_OP_CMP_NE)
    {
        if ((left.one & right.zero) || (left.zero & right.one))
            return constant_bits(op == ANVIL_OP_CMP_NE, 1);
        if (identical || (minimum_left == maximum_left && minimum_right == maximum_right))
            return constant_bits((minimum_left == minimum_right) == (op == ANVIL_OP_CMP_EQ), 1);
    }

    if (op == ANVIL_OP_CMP_UGT || op == ANVIL_OP_CMP_UGE)
    {
        anvil_known_bits_t swap = left;
        left = right;
        right = swap;
        return compare_bits(op == ANVIL_OP_CMP_UGT ? ANVIL_OP_CMP_ULT : ANVIL_OP_CMP_ULE, left, right, width, identical);
    }

    if (op == ANVIL_OP_CMP_ULT)
    {
        if (maximum_left < minimum_right)
            return constant_bits(true, 1);
        if (identical || minimum_left >= maximum_right)
            return constant_bits(false, 1);
    }
    else if (op == ANVIL_OP_CMP_ULE)
    {
        if (identical || maximum_left <= minimum_right)
            return constant_bits(true, 1);
        if (minimum_left > maximum_right)
            return constant_bits(false, 1);
    }

    return (anvil_known_bits_t){ 0 };
}

enum { TABLE_ELEMENT_LIMIT = 4096 };

/* Whether every step over `type` is a whole number of `element`s: an
 * integer of its size, or arrays of them. */
static bool steps_over(anvil_type_t *type, const anvil_type_t *element)
{
    while (type && type->kind == ANVIL_TYPE_ARRAY)
        type = type->data.array.elem;
    return type && anvil_type_is_integer(type) && type->size == element->size;
}

/* Narrows `bits` to those every integer of `init` shares (elements an
 * aggregate leaves out are zero, and anvil_const_zero is zero throughout);
 * false for other content or past the budget. */
static bool initializer_bits(const anvil_value_t *init, uint64_t mask, anvil_known_bits_t *bits, size_t *budget)
{
    if (init->kind == ANVIL_VAL_CONST_ZERO)
    {
        bits->one = 0;
        return true;
    }
    if (init->kind == ANVIL_VAL_CONST_INT)
    {
        if (!*budget)
            return false;
        (*budget)--;
        bits->zero &= ~init->data.u & mask;
        bits->one &= init->data.u & mask;
        return true;
    }
    if (init->kind != ANVIL_VAL_CONST_ARRAY || init->type->kind != ANVIL_TYPE_ARRAY)
        return false;
    for (size_t element = 0; element < init->data.aggregate.num_elements; element++)
        if (!initializer_bits(init->data.aggregate.elements[element], mask, bits, budget))
            return false;
    if (init->data.aggregate.num_elements < init->type->data.array.count)
        bits->one = 0;
    return true;
}

/* A load from a read-only global this module defines, through GEPs that
 * step over whole elements of the loaded type: whatever the indices (an
 * access in bounds), it reads one element, so the bits every element
 * shares (a table of nibbles reads values below 16). */
static anvil_known_bits_t table_bits(const anvil_instr_t *load, uint64_t mask)
{
    anvil_known_bits_t unknown = { 0 };
    const anvil_type_t *type = load->result->type;
    const anvil_value_t *pointer = load->operands[0];
    if (load->memory_access.is_volatile)
        return unknown;
    for (; pointer->kind == ANVIL_VAL_INSTR && pointer->data.instr->op == ANVIL_OP_GEP; pointer = pointer->data.instr->operands[0])
        if (!steps_over(pointer->data.instr->aux_type, type))
            return unknown;
    if (!anvil_global_is_constant(pointer) || pointer->data.global.is_declaration || !pointer->data.global.init ||
        pointer->data.global.linkage == ANVIL_LINK_WEAK || pointer->data.global.linkage == ANVIL_LINK_COMMON ||
        !steps_over(pointer->data.global.init->type, type))
        return unknown;
    anvil_known_bits_t bits = { .zero = mask, .one = mask };
    size_t budget = TABLE_ELEMENT_LIMIT;
    return initializer_bits(pointer->data.global.init, mask, &bits, &budget) ? bits : unknown;
}

/* The bits of a count that is at most `most`: every bit above its
 * highest one is zero. */
static anvil_known_bits_t count_bits(unsigned most, uint64_t mask)
{
    return (anvil_known_bits_t){ .zero = mask & ~anvil_opt_width_mask(anvil_bit_length(most)), .one = 0 };
}

/* CTPOP, CTLZ and CTTZ count at most the bits the operand may have set
 * (CTPOP), or the zeros before a known one bit (CTLZ, CTTZ); BSWAP moves
 * each byte's facts with it. */
static anvil_known_bits_t bit_operation_bits(anvil_op_t op, anvil_known_bits_t left, unsigned width, uint64_t mask)
{
    uint64_t maybe = mask & ~left.zero;
    switch (op)
    {
        case ANVIL_OP_CTPOP:
            return count_bits((unsigned)anvil_opt_bit_operation(ANVIL_OP_CTPOP, maybe, width), mask);
        case ANVIL_OP_CTLZ:
            return count_bits(left.one ? (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTLZ, left.one, width) : width, mask);
        case ANVIL_OP_CTTZ:
            return count_bits(left.one ? (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTTZ, left.one, width) : width, mask);
        case ANVIL_OP_BSWAP:
            return (anvil_known_bits_t){ .zero = anvil_opt_bit_operation(ANVIL_OP_BSWAP, left.zero, width),
                                  .one = anvil_opt_bit_operation(ANVIL_OP_BSWAP, left.one, width) };
        default:
            return (anvil_known_bits_t){ 0 };
    }
}

static anvil_known_bits_t evaluate_bits(const anvil_def_use_t *uses, const anvil_known_bits_t *facts, const anvil_instr_t *instr)
{
    anvil_known_bits_t unknown = { 0 };
    if (!instr->result || !anvil_type_is_integer(instr->result->type))
        return unknown;

    unsigned width = anvil_type_bit_width(instr->result->type);
    uint64_t mask = anvil_opt_width_mask(width);
    if (instr->op == ANVIL_OP_PHI || instr->op == ANVIL_OP_SELECT)
    {
        anvil_known_bits_t result = { .zero = mask, .one = mask };
        size_t first = instr->op == ANVIL_OP_SELECT ? 1 : 0;
        if (instr->num_operands <= first)
            return unknown;

        for (size_t operand = first; operand < instr->num_operands; operand++)
        {
            anvil_known_bits_t incoming = operand_bits(uses, facts, instr->operands[operand]);
            result.zero &= incoming.zero;
            result.one &= incoming.one;
        }

        return result;
    }

    if (!instr->num_operands)
        return unknown;

    anvil_known_bits_t left = operand_bits(uses, facts, instr->operands[0]);
    anvil_known_bits_t right = instr->num_operands > 1 ? operand_bits(uses, facts, instr->operands[1]) : unknown;
    switch (instr->op)
    {
        case ANVIL_OP_LOAD:
            return table_bits(instr, mask);
        case ANVIL_OP_AND:
            return (anvil_known_bits_t){ .zero = left.zero | right.zero, .one = left.one & right.one };
        case ANVIL_OP_OR:
            return (anvil_known_bits_t){ .zero = left.zero & right.zero, .one = left.one | right.one };
        case ANVIL_OP_XOR:
            return (anvil_known_bits_t){ .zero = (left.zero & right.zero) | (left.one & right.one),
                                  .one = (left.zero & right.one) | (left.one & right.zero) };
        case ANVIL_OP_NOT:
            return (anvil_known_bits_t){ .zero = left.one, .one = left.zero };
        case ANVIL_OP_CTPOP:
        case ANVIL_OP_CTLZ:
        case ANVIL_OP_CTTZ:
        case ANVIL_OP_BSWAP:
            return bit_operation_bits(instr->op, left, width, mask);
        case ANVIL_OP_ADD:
        case ANVIL_OP_SUB:
            return add_bits(left, right, width, instr->op == ANVIL_OP_SUB);
        case ANVIL_OP_TRUNC:
            return (anvil_known_bits_t){ .zero = left.zero & mask, .one = left.one & mask };
        case ANVIL_OP_BITCAST:
            /* Between integers of one width (signed and unsigned): the same bits. */
            if (anvil_type_is_integer(instr->operands[0]->type) && anvil_type_bit_width(instr->operands[0]->type) == width)
                return left;
            return unknown;
        case ANVIL_OP_ZEXT:
        case ANVIL_OP_SEXT:
        {
            unsigned source_width = anvil_type_bit_width(instr->operands[0]->type);
            uint64_t upper = mask & ~anvil_opt_width_mask(source_width);
            uint64_t sign = anvil_opt_sign_bit(source_width);
            if (instr->op == ANVIL_OP_ZEXT || (left.zero & sign))
                left.zero |= upper;
            else if (left.one & sign)
                left.one |= upper;

            return left;
        }
        case ANVIL_OP_SHL:
        case ANVIL_OP_SHR:
        case ANVIL_OP_SAR:
        {
            unsigned shift_width = anvil_type_bit_width(instr->operands[1]->type);
            if ((right.zero | right.one) != anvil_opt_width_mask(shift_width) || right.one >= width)
                return unknown;

            unsigned shift = (unsigned)right.one;
            if (!shift)
                return left;
            if (instr->op == ANVIL_OP_SHL)
                return (anvil_known_bits_t){ .zero = ((left.zero << shift) | anvil_opt_width_mask(shift)) & mask, .one = (left.one << shift) & mask };

            uint64_t upper = mask & ~anvil_opt_width_mask(width - shift);
            anvil_known_bits_t result = { .zero = left.zero >> shift, .one = left.one >> shift };
            if (instr->op == ANVIL_OP_SHR || (left.zero & anvil_opt_sign_bit(width)))
                result.zero |= upper;
            else if (left.one & anvil_opt_sign_bit(width))
                result.one |= upper;

            return result;
        }
        case ANVIL_OP_CMP_EQ:
        case ANVIL_OP_CMP_NE:
        case ANVIL_OP_CMP_LT:
        case ANVIL_OP_CMP_LE:
        case ANVIL_OP_CMP_GT:
        case ANVIL_OP_CMP_GE:
        case ANVIL_OP_CMP_ULT:
        case ANVIL_OP_CMP_ULE:
        case ANVIL_OP_CMP_UGT:
        case ANVIL_OP_CMP_UGE:
            return compare_bits(instr->op, left, right, anvil_type_bit_width(instr->operands[0]->type), instr->operands[0] == instr->operands[1]);
        default:
            return unknown;
    }
}

static void replace_result(const anvil_def_use_t *uses, size_t index, anvil_value_t *same)
{
    anvil_value_t *result = uses->instructions[index]->result;
    for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
    {
        anvil_instr_t *user = uses->instructions[uses->users[use]];
        for (size_t operand = 0; operand < user->num_operands; operand++)
            if (user->operands[operand] == result)
                user->operands[operand] = same;
    }
}

/* Partial facts, for a value not fully known: a sign bit known zero makes
 * a signed operation its unsigned form (sext -> zext, sar -> shr, sdiv and
 * smod by 2^k -> shr and and), an AND clearing only bits already known
 * zero is its operand, and so is an extension of its own truncation when
 * the bits the truncation dropped (and, for sext, its sign bit) are known
 * zero.  The constant is made before anything changes. */
static bool rewrite_partial(anvil_ctx_t *ctx, const anvil_def_use_t *uses, const anvil_known_bits_t *facts, size_t index)
{
    anvil_instr_t *instr = uses->instructions[index];
    unsigned width = anvil_type_bit_width(instr->result->type);
    anvil_known_bits_t left = operand_bits(uses, facts, instr->operands[0]);
    bool sign_zero = (left.zero & anvil_opt_sign_bit(width)) != 0;
    int shift;
    switch (instr->op)
    {
        case ANVIL_OP_ZEXT:
        case ANVIL_OP_SEXT:
        {
            unsigned source = anvil_type_bit_width(instr->operands[0]->type);
            if (!source)
                return false;
            const anvil_value_t *narrow = instr->operands[0];
            anvil_instr_t *trunc = narrow->kind == ANVIL_VAL_INSTR && narrow->data.instr->op == ANVIL_OP_TRUNC ? narrow->data.instr : NULL;
            if (trunc && anvil_types_equal(trunc->operands[0]->type, instr->result->type))
            {
                uint64_t dropped = anvil_opt_width_mask(width) & ~anvil_opt_width_mask(instr->op == ANVIL_OP_SEXT ? source - 1 : source);
                if ((operand_bits(uses, facts, trunc->operands[0]).zero & dropped) == dropped)
                {
                    replace_result(uses, index, trunc->operands[0]);
                    return true;
                }
            }
            if (instr->op == ANVIL_OP_ZEXT || !((left.zero >> (source - 1)) & 1))
                return false;
            instr->op = ANVIL_OP_ZEXT;
            return true;
        }
        case ANVIL_OP_SAR:
            if (!sign_zero)
                return false;
            instr->op = ANVIL_OP_SHR;
            return true;
        case ANVIL_OP_SDIV:
        case ANVIL_OP_SMOD:
        {
            if (!sign_zero || instr->num_operands != 2 || !anvil_opt_power_of_two(instr->operands[1], &shift))
                return false;
            bool divide = instr->op == ANVIL_OP_SDIV;
            int64_t value = divide ? shift : (int64_t)(anvil_opt_width_mask((unsigned)shift));
            anvil_value_t *operand = anvil_opt_make_const_int(ctx, instr->result->type, value);
            if (!operand)
                return false;
            instr->op = divide ? ANVIL_OP_SHR : ANVIL_OP_AND;
            instr->operands[1] = operand;
            return true;
        }
        case ANVIL_OP_AND:
        {
            if (instr->num_operands != 2)
                return false;
            uint64_t mask = anvil_opt_width_mask(width);
            for (size_t side = 0; side < 2; side++)
            {
                const anvil_value_t *constant = instr->operands[1 - side];
                if (constant->kind != ANVIL_VAL_CONST_INT)
                    continue;
                anvil_known_bits_t value = operand_bits(uses, facts, instr->operands[side]);
                if (~(uint64_t)constant->data.i & mask & ~value.zero)
                    continue;
                replace_result(uses, index, instr->operands[side]);
                return true;
            }
            return false;
        }
        default:
            return false;
    }
}

anvil_known_bits_t anvil_opt_value_known_bits(const anvil_def_use_t *uses, const anvil_known_bits_t *facts, const anvil_value_t *value)
{
    return operand_bits(uses, facts, value);
}

anvil_known_bits_t *anvil_opt_known_bits(anvil_ctx_t *ctx, const anvil_def_use_t *uses)
{
    size_t count = uses->count ? uses->count : 1;
    anvil_known_bits_t *facts = anvil_ctx_calloc(ctx, count, sizeof(*facts));
    size_t *worklist = anvil_ctx_calloc(ctx, count, sizeof(*worklist));
    bool *queued = anvil_ctx_calloc(ctx, count, sizeof(*queued));
    if (!facts || !worklist || !queued)
    {
        free(facts);
        free(worklist);
        free(queued);
        return NULL;
    }

    for (size_t index = 0; index < uses->count; index++)
    {
        worklist[index] = index;
        queued[index] = true;
    }

    size_t head = 0;
    size_t tail = 0;
    size_t pending = uses->count;
    while (pending)
    {
        size_t index = worklist[head];
        head = (head + 1) % uses->count;
        pending--;
        queued[index] = false;
        anvil_known_bits_t next = evaluate_bits(uses, facts, uses->instructions[index]);
        if (next.zero == facts[index].zero && next.one == facts[index].one)
            continue;

        facts[index] = next;
        for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
        {
            size_t user = uses->users[use];
            if (!queued[user])
            {
                queued[user] = true;
                worklist[tail] = user;
                tail = (tail + 1) % uses->count;
                pending++;
            }
        }
    }
    free(worklist);
    free(queued);
    return facts;
}

anvil_pass_result_t anvil_pass_known_bits(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->blocks)
        return ANVIL_PASS_RUN_UNCHANGED;

    anvil_def_use_t uses;
    if (!anvil_def_use_build(func, &uses))
        return ANVIL_PASS_RUN_ERROR;

    anvil_known_bits_t *facts = anvil_opt_known_bits(ctx, &uses);
    if (!facts)
    {
        anvil_def_use_destroy(&uses);
        return ANVIL_PASS_RUN_ERROR;
    }

    /* Values fully known become constants below; rewriting one here could
     * hand its readers an operand that folding then erases. */
    bool changed = false;
    for (size_t index = 0; index < uses.count; index++)
    {
        anvil_instr_t *instr = uses.instructions[index];
        if (instr->result && anvil_type_is_integer(instr->result->type) && instr->num_operands &&
            (facts[index].zero | facts[index].one) != anvil_opt_width_mask(anvil_type_bit_width(instr->result->type)))
            changed |= rewrite_partial(ctx, &uses, facts, index);
    }

    for (size_t index = 0; index < uses.count; index++)
    {
        anvil_instr_t *instr = uses.instructions[index];
        if (!instr->result || !anvil_type_is_integer(instr->result->type))
            continue;

        unsigned width = anvil_type_bit_width(instr->result->type);
        if ((facts[index].zero | facts[index].one) != anvil_opt_width_mask(width))
            continue;

        anvil_value_t *constant = width == 1 ? anvil_const_i1(ctx, facts[index].one != 0) :
                                  anvil_opt_make_const_int(ctx, instr->result->type, (int64_t)facts[index].one);
        if (!constant)
            break;

        for (size_t use = uses.use_offsets[index]; use < uses.use_offsets[index + 1]; use++)
        {
            anvil_instr_t *user = uses.instructions[uses.users[use]];
            for (size_t operand = 0; operand < user->num_operands; operand++)
            {
                if (user->operands[operand] == instr->result)
                    user->operands[operand] = constant;
            }
        }

        anvil_opt_erase_instr(instr);
        changed = true;
    }

    free(facts);
    anvil_def_use_destroy(&uses);
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;

    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
