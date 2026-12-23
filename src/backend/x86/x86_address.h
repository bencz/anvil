/* x86 memory operands, common to the i386 and x86-64 backends. */
#ifndef ANVIL_X86_ADDRESS_H
#define ANVIL_X86_ADDRESS_H

#include "anvil/anvil.h"
#include "anvil/anvil_machine.h"
#include "../common/mir_isel.h"
#include "x86_tuning.h"

#include <stdbool.h>
#include <stdint.h>

/* base + index * {1,2,4,8} + disp32 for every access width, the index as
 * wide as the address (an anvil_mir_address_mode_fn). */
static inline bool x86_address_mode(void *user, unsigned scale, int64_t disp, uint16_t access_bits, anvil_mir_index_extend_t extend)
{
    (void)user;
    (void)access_bits;
    return extend == ANVIL_MIR_INDEX_PLAIN && (scale == 0 || scale == 1 || scale == 2 || scale == 4 || scale == 8) && anvil_mir_isel_fits_int32(disp);
}

/* add, sub, and, or and xor take memory as their destination at every
 * general-register width and address form, the operand a register or an
 * immediate (an anvil_mir_memory_update_fn; a constant no immediate holds
 * stays in a register: x86_gas_use_takes_immediate). */
static inline bool x86_memory_update(void *user, const anvil_mir_memory_update_t *update)
{
    (void)user;
    (void)update;
    return true;
}

/* anvil_backend_ops_t.indexed_displacement: any disp32, any width. */
static inline bool x86_indexed_displacement(anvil_backend_t *be, int64_t displacement, size_t access_bytes)
{
    (void)be;
    (void)access_bytes;
    return x86_address_mode(NULL, 1, displacement, 0, ANVIL_MIR_INDEX_PLAIN);
}

/* anvil_backend_ops_t.shift_subtract_multiplies: imul takes at least three
 * cycles on every x86 core, a copy, shl and sub two. */
static inline bool x86_shift_subtract_multiplies(anvil_backend_t *be)
{
    (void)be;
    return true;
}

/* anvil_backend_ops_t.select_spreads_constant_adds: a select is a mov and
 * a cmov (no immediate form), or before the P6 a branch around a mov, and
 * an add of a constant into another register one lea. */
static inline bool x86_select_spreads_constant_adds(anvil_backend_t *be)
{
    (void)be;
    return true;
}

/* anvil_backend_ops_t.division_cost: div and idiv take some 20 cycles on a
 * word and 40 on a quadword (Core 2 to Skylake, K8 to Zen 2), the
 * remainder in EDX beside the quotient. */
static inline unsigned x86_division_cost(anvil_backend_t *be, anvil_op_t operation, anvil_type_t *type)
{
    (void)be;
    (void)operation;
    return anvil_type_bit_width(type) > 32 ? 40 : 20;
}

/* anvil_backend_ops_t.compare_immediate on x86-64: cmp takes an imm32,
 * sign-extended on 64-bit operands. */
static inline bool x86_64_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned)
{
    (void)is_unsigned;
    return (bits <= 32 || anvil_mir_isel_fits_int32(value)) && !x86_tuning_compare_stalls(be, value, bits);
}

/* anvil_backend_ops_t.operation_immediate on x86-64: add, sub, imul, and,
 * or and xor take an imm32, sign-extended on 64-bit operands, as cmp does. */
static inline bool x86_64_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits)
{
    (void)op;
    return x86_64_compare_immediate(be, value, bits, false);
}

/* anvil_backend_ops_t.operation_immediate on i386: an imm32, and a 64-bit
 * operand works on each of its words against one, except a multiply (a
 * product of pairs). */
static inline bool x86_32_operation_immediate(anvil_backend_t *be, anvil_op_t op, int64_t value, unsigned bits)
{
    (void)be;
    (void)value;
    return op != ANVIL_OP_MUL || bits <= 32;
}

/* anvil_backend_ops_t.compare_immediate on i386: cmp takes an imm32, and a
 * 64-bit operand compares its two words, each against one. */
static inline bool x86_32_compare_immediate(anvil_backend_t *be, int64_t value, unsigned bits, bool is_unsigned)
{
    (void)is_unsigned;
    return !x86_tuning_compare_stalls(be, value, bits);
}

#endif
