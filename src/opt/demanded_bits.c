/* Demanded bits: for every integer value, the bits of it some reader
 * observes, solved backward from the readers that observe whole values
 * (stores, calls, returns, compares, addresses, divisions...). */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>

struct anvil_demanded_bits {
    const anvil_def_use_t *uses;
    uint64_t *demanded;
};

/* Every bit up to the highest one of `bits`: what an add, sub, mul or neg
 * reads of its operands to produce those bits of its result (carries move
 * up only). */
static uint64_t low_bits_through(uint64_t bits)
{
    return anvil_opt_width_mask(anvil_bit_length(bits));
}

static bool constant_count(const anvil_instr_t *reader, unsigned width, unsigned *count)
{
    const anvil_value_t *amount = reader->operands[1];
    if (amount->kind != ANVIL_VAL_CONST_INT || amount->data.u >= width)
        return false;
    *count = (unsigned)amount->data.u;
    return true;
}

/* The bits of `reader`'s operand `operand` it reads to produce the
 * `demanded` bits of its result.  A no-wrap reader reads every bit: its
 * flag (and the facts drawn from it) holds of the whole operands. */
static uint64_t operand_demand(const anvil_value_facts_t *facts, const anvil_instr_t *reader, size_t operand, uint64_t demanded)
{
    const anvil_value_t *value = reader->operands[operand];
    unsigned width = anvil_opt_int_width(value);
    uint64_t all = anvil_opt_width_mask(width);
    unsigned result_width = reader->result ? anvil_opt_int_width(reader->result) : 0;
    if (!result_width || reader->no_wrap)
        return all;
    unsigned count;
    switch (reader->op) {
    case ANVIL_OP_AND:
    case ANVIL_OP_OR: {
        /* A bit the other operand fixes (known zero for AND, one for OR)
         * is not read here, unless this operand's facts fix it too: then
         * both operands stay demanded there, so whichever fact a rewrite
         * relies on is at a bit its owner's readers observe. */
        anvil_int_facts_t own = anvil_opt_facts_of(facts, value);
        anvil_int_facts_t other = anvil_opt_facts_of(facts, reader->operands[1 - operand]);
        uint64_t fixed = reader->op == ANVIL_OP_AND ? other.zero & ~own.zero : other.one & ~own.one;
        return demanded & ~fixed & all;
    }
    case ANVIL_OP_XOR:
    case ANVIL_OP_NOT:
    case ANVIL_OP_BITCAST:
        return demanded & all;
    case ANVIL_OP_SHL:
        if (operand == 1)
            return all;
        return constant_count(reader, width, &count) ? (demanded >> count) & all : low_bits_through(demanded) & all;
    case ANVIL_OP_SHR:
        if (operand == 1 || !constant_count(reader, width, &count))
            return all;
        return (demanded << count) & all;
    case ANVIL_OP_SAR:
        if (operand == 1 || !constant_count(reader, width, &count))
            return all;
        return ((demanded << count) & all) | ((demanded & ~(all >> count)) ? anvil_opt_sign_bit(width) : 0);
    case ANVIL_OP_TRUNC:
        return demanded & all;
    case ANVIL_OP_ZEXT:
        return demanded & all;
    case ANVIL_OP_SEXT:
        return (demanded & all) | ((demanded & ~all) ? anvil_opt_sign_bit(width) : 0);
    case ANVIL_OP_SELECT:
        return operand == 0 ? all : demanded & all;
    case ANVIL_OP_PHI:
        return demanded & all;
    default:
        return anvil_opt_low_bits_from_low(reader->op) ? low_bits_through(demanded) & all : all;
    }
}

uint64_t anvil_opt_demanded(const anvil_demanded_bits_t *state, const anvil_value_t *value)
{
    unsigned width = anvil_opt_int_width(value);
    size_t index = state && value ? anvil_def_use_definition(state->uses, value) : SIZE_MAX;
    if (index == SIZE_MAX)
        return anvil_opt_width_mask(width);
    return state->demanded[index];
}

void anvil_opt_demanded_bits_destroy(anvil_demanded_bits_t *state)
{
    if (!state)
        return;
    free(state->demanded);
    free(state);
}

anvil_demanded_bits_t *anvil_opt_demanded_bits(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_value_facts_t *facts)
{
    anvil_ctx_t *ctx = func->owner_ctx;
    size_t count = uses->count;
    anvil_demanded_bits_t *state = anvil_ctx_calloc(ctx, 1, sizeof(*state));
    uint64_t *demanded = state ? anvil_ctx_calloc(ctx, count ? count : 1, sizeof(*demanded)) : NULL;
    size_t *queue = demanded ? anvil_ctx_malloc(ctx, (count ? count : 1) * sizeof(*queue)) : NULL;
    bool *queued = queue ? anvil_ctx_calloc(ctx, count ? count : 1, sizeof(*queued)) : NULL;
    if (!queued) {
        free(queue);
        free(demanded);
        free(state);
        return NULL;
    }
    state->uses = uses;
    state->demanded = demanded;
    /* A circular queue holds each instruction at most once; readers come
     * first (reverse order), so most values settle in one sweep. */
    size_t head = 0, length = 0;
    for (size_t index = count; index-- > 0;) {
        queue[length++] = index;
        queued[index] = true;
    }
    while (length) {
        size_t reader_index = queue[head];
        head = (head + 1) % count;
        length--;
        queued[reader_index] = false;
        const anvil_instr_t *reader = uses->instructions[reader_index];
        uint64_t reader_demand = reader->result ? demanded[reader_index] : 0;
        for (size_t operand = 0; operand < reader->num_operands; operand++) {
            const anvil_value_t *value = reader->operands[operand];
            size_t index = anvil_opt_int_width(value) ? anvil_def_use_definition(uses, value) : SIZE_MAX;
            if (index == SIZE_MAX)
                continue;
            uint64_t grown = demanded[index] | operand_demand(facts, reader, operand, reader_demand);
            if (grown == demanded[index])
                continue;
            demanded[index] = grown;
            if (!queued[index]) {
                queue[(head + length) % count] = index;
                length++;
                queued[index] = true;
            }
        }
    }
    free(queue);
    free(queued);
    return state;
}
