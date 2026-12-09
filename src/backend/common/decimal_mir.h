/* ANVIL_MIR_OP_DECIMAL's immediate: the decimal routine in its low bits,
 * then the decimal type of each operand in DECIMAL_MIR_OPERAND_BITS (the
 * precision, the scale, the encoding and whether it is signed), for a
 * target that performs decimal operations in its own instructions. */
#ifndef ANVIL_BACKEND_DECIMAL_MIR_H
#define ANVIL_BACKEND_DECIMAL_MIR_H

#include "anvil/anvil_internal.h"

#include <stdbool.h>
#include <stdint.h>

enum {
    DECIMAL_MIR_ROUTINE_BITS = 4,
    DECIMAL_MIR_DIGIT_BITS = 5,
    DECIMAL_MIR_ENCODING_BITS = 2,
    DECIMAL_MIR_OPERAND_BITS = 2 * DECIMAL_MIR_DIGIT_BITS + DECIMAL_MIR_ENCODING_BITS + 1,
    DECIMAL_MIR_OPERANDS = 3
};

_Static_assert(ANVIL_DECIMAL_ROUTINES <= 1 << DECIMAL_MIR_ROUTINE_BITS, "a routine fits its field");
_Static_assert(ANVIL_DECIMAL_OPERATION_DIGITS < 1 << DECIMAL_MIR_DIGIT_BITS, "31 digits fit a field");
_Static_assert(DECIMAL_MIR_ROUTINE_BITS + DECIMAL_MIR_OPERANDS * DECIMAL_MIR_OPERAND_BITS < 63, "the immediate holds them all");

/* An operand's decimal type. */
typedef struct {
    unsigned precision;
    unsigned scale;
    anvil_decimal_encoding_t encoding;
    bool is_signed;
} anvil_decimal_operand_t;

/* The operand a run-time routine's descriptor argument names (anvil_decimal_descriptor). */
static inline anvil_decimal_operand_t anvil_decimal_operand_of(uint32_t descriptor)
{
    anvil_decimal_operand_t operand = {
        descriptor & ANVIL_DECIMAL_DESC_FIELD_MASK,
        descriptor >> ANVIL_DECIMAL_DESC_SCALE_SHIFT & ANVIL_DECIMAL_DESC_FIELD_MASK,
        (anvil_decimal_encoding_t)(descriptor >> ANVIL_DECIMAL_DESC_ENCODING_SHIFT & ANVIL_DECIMAL_DESC_FIELD_MASK),
        (descriptor & ANVIL_DECIMAL_DESC_SIGNED) != 0,
    };
    return operand;
}

static inline int64_t anvil_decimal_mir_imm(anvil_decimal_routine_t routine, const anvil_decimal_operand_t *operands, unsigned count)
{
    uint64_t imm = (uint64_t)routine;
    for (unsigned i = 0; i < count; i++) {
        uint64_t field = operands[i].precision | (uint64_t)operands[i].scale << DECIMAL_MIR_DIGIT_BITS |
                         (uint64_t)operands[i].encoding << 2 * DECIMAL_MIR_DIGIT_BITS |
                         (uint64_t)operands[i].is_signed << (2 * DECIMAL_MIR_DIGIT_BITS + DECIMAL_MIR_ENCODING_BITS);
        imm |= field << (DECIMAL_MIR_ROUTINE_BITS + i * DECIMAL_MIR_OPERAND_BITS);
    }
    return (int64_t)imm;
}

static inline anvil_decimal_routine_t anvil_decimal_mir_routine(int64_t imm)
{
    return (anvil_decimal_routine_t)((uint64_t)imm & ((1u << DECIMAL_MIR_ROUTINE_BITS) - 1));
}

static inline anvil_decimal_operand_t anvil_decimal_mir_operand(int64_t imm, unsigned index)
{
    uint64_t field = (uint64_t)imm >> (DECIMAL_MIR_ROUTINE_BITS + index * DECIMAL_MIR_OPERAND_BITS);
    uint64_t digits = (1u << DECIMAL_MIR_DIGIT_BITS) - 1;
    anvil_decimal_operand_t operand = {
        (unsigned)(field & digits),
        (unsigned)(field >> DECIMAL_MIR_DIGIT_BITS & digits),
        (anvil_decimal_encoding_t)(field >> 2 * DECIMAL_MIR_DIGIT_BITS & ((1u << DECIMAL_MIR_ENCODING_BITS) - 1)),
        (field >> (2 * DECIMAL_MIR_DIGIT_BITS + DECIMAL_MIR_ENCODING_BITS) & 1) != 0,
    };
    return operand;
}

#endif
