/* Legalization of 64-bit integer operations for targets whose general
 * registers hold 32 bits.  A 64-bit value travels as a pair of 32-bit
 * virtual registers; these helpers express every operation with
 * target-independent MachineIR (carries through unsigned compares), and
 * reach the target only to call a run-time helper (multiplication,
 * division, variable shifts, floating conversions) in its calling
 * convention. */
#ifndef ANVIL_BACKEND_WIDE_MIR_H
#define ANVIL_BACKEND_WIDE_MIR_H

#include "anvil/anvil.h"
#include "anvil/anvil_machine.h"
#include "lower_map.h"
#include "runtime_helpers.h"
#include <stdbool.h>
#include <stdint.h>

/* A 64-bit value (hi set) or, as a helper operand, one register value
 * (hi == ANVIL_MIR_NO_VREG, the value in lo). */
typedef struct {
    anvil_mir_vreg_t hi;
    anvil_mir_vreg_t lo;
} anvil_wide_pair_t;

typedef struct anvil_wide_target {
    /* Calls the run-time helper `name` with the target's C calling
     * convention.  `result` vregs are allocated by the caller and must be
     * defined by the call sequence. */
    bool (*call_helper)(void *ctx, const char *name, const anvil_wide_pair_t *args, size_t num_args,
                        anvil_wide_pair_t result);
    void *ctx;
    /* The ABI's run-time library names. */
    const anvil_runtime_helpers_t *helpers;
} anvil_wide_target_t;

/* What a 64-bit operand's high half holds: zeros or copies of the low
 * half's sign (an extension of a 32-bit value, or a value whose facts
 * say so: anvil_instr_t's upper_half_zero and upper_half_sign), or not
 * known. */
typedef enum {
    ANVIL_WIDE_FULL,
    ANVIL_WIDE_ZEXT,
    ANVIL_WIDE_SEXT,
} anvil_wide_origin_t;

/* Whether a 64-bit value is unsigned (its pair's high half then is). */
static inline bool anvil_wide_value_unsigned(const anvil_value_t *value)
{
    return value && value->type && value->type->kind == ANVIL_TYPE_U64;
}

/* A 64-bit value's pair in a lowering's map (anvil_lower_map_t). */
static inline bool anvil_lower_pair_put(anvil_lower_map_t *map, const anvil_value_t *value, anvil_mir_vreg_t hi, anvil_mir_vreg_t lo, bool is_unsigned)
{
    return hi != ANVIL_MIR_NO_VREG && lo != ANVIL_MIR_NO_VREG && anvil_lower_map_put(map, value, hi, lo, is_unsigned);
}

static inline bool anvil_lower_wide_put(anvil_lower_map_t *map, const anvil_value_t *value, anvil_wide_pair_t pair)
{
    return anvil_lower_pair_put(map, value, pair.hi, pair.lo, anvil_wide_value_unsigned(value));
}

static inline bool anvil_lower_pair_get(const anvil_lower_map_t *map, const anvil_value_t *value, anvil_mir_vreg_t *hi, anvil_mir_vreg_t *lo,
                                        bool *is_unsigned)
{
    const anvil_lower_map_entry_t *entry = anvil_lower_map_find(map, value);
    if (!entry)
        return false;
    if (hi)
        *hi = (anvil_mir_vreg_t)entry->first;
    if (lo)
        *lo = (anvil_mir_vreg_t)entry->second;
    if (is_unsigned)
        *is_unsigned = entry->flag;
    return true;
}

/* A 64-bit constant: an integer constant's own, or one the lowering
 * computed for the value and recorded. */
static inline bool anvil_lower_constant_put(anvil_lower_map_t *map, const anvil_value_t *value, int64_t constant)
{
    return anvil_lower_map_put(map, value, constant, 0, false);
}

static inline bool anvil_lower_constant_get(const anvil_lower_map_t *map, const anvil_value_t *value, int64_t *constant)
{
    if (value && value->kind == ANVIL_VAL_CONST_INT) {
        if (constant)
            *constant = value->data.i;
        return true;
    }
    const anvil_lower_map_entry_t *entry = anvil_lower_map_find(map, value);
    if (entry && constant)
        *constant = entry->first;
    return entry != NULL;
}

/* New pair; the high half carries the value's signedness. */
bool anvil_wide_new(anvil_mir_func_t *mir, bool is_unsigned, anvil_wide_pair_t *out);

bool anvil_wide_constant(anvil_mir_func_t *mir, int64_t value, bool is_unsigned, anvil_wide_pair_t *out);

/* ADD, SUB, MUL, SDIV, UDIV, SMOD, UMOD, AND, OR, XOR. */
bool anvil_wide_binary(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_op_t op,
                       anvil_wide_pair_t a, anvil_wide_pair_t b, bool is_unsigned, anvil_wide_pair_t *out);

/* a + b or (`subtract`) a - b, a high half that the operands' origins
 * show to be zero not added. */
bool anvil_wide_add_sub(anvil_mir_func_t *mir, bool subtract, anvil_wide_pair_t a, anvil_wide_origin_t a_origin, anvil_wide_pair_t b,
                        anvil_wide_origin_t b_origin, bool is_unsigned, anvil_wide_pair_t *out);

/* a * b without a run-time call where the target computes the high word of
 * a word product (`multiply_high`: ANVIL_OP_UMULH and ANVIL_OP_SMULH priced
 * as scalars): lo = a.lo * b.lo, hi = umulh(a.lo, b.lo) + a.lo * b.hi +
 * a.hi * b.lo, a term over a zero high half dropped; two extensions of one
 * kind are one product and its smulh or umulh.  Otherwise the helper. */
bool anvil_wide_multiply(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_wide_pair_t a, anvil_wide_origin_t a_origin,
                         anvil_wide_pair_t b, anvil_wide_origin_t b_origin, bool multiply_high, bool is_unsigned, anvil_wide_pair_t *out);

/* SHL, SHR (logical), SAR.  A known count (0..63) expands inline, from
 * the low word alone where `a_origin` makes the high word follow it;
 * otherwise `count` (32-bit) is passed to the helper. */
bool anvil_wide_shift(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_op_t op, anvil_wide_pair_t a, anvil_wide_origin_t a_origin,
                      anvil_mir_vreg_t count, bool count_known, int64_t known_count, bool is_unsigned, anvil_wide_pair_t *out);

bool anvil_wide_neg(anvil_mir_func_t *mir, anvil_wide_pair_t a, bool is_unsigned, anvil_wide_pair_t *out);
bool anvil_wide_not(anvil_mir_func_t *mir, anvil_wide_pair_t a, bool is_unsigned, anvil_wide_pair_t *out);

/* A compare of pairs as branches: each test compares the high words
 * (`high`) or the low words with `op`, and each outcome is the compare's
 * result (ANVIL_WIDE_TRUE, ANVIL_WIDE_FALSE) or a later test's index. */
enum { ANVIL_WIDE_TRUE = -1, ANVIL_WIDE_FALSE = -2 };
typedef struct {
    anvil_mir_opcode_t op;
    bool high;
    int if_true, if_false;
} anvil_wide_test_t;
/* The tests of an integer compare (MIR CMP_* opcode), high words first;
 * their count, 0 for another opcode. */
size_t anvil_wide_compare_tests(anvil_mir_opcode_t op, anvil_wide_test_t tests[3]);
/* Integer compare (MIR CMP_* opcode) into an 8-bit boolean. */
bool anvil_wide_compare(anvil_mir_func_t *mir, anvil_mir_opcode_t op, anvil_wide_pair_t a, anvil_wide_pair_t b,
                        anvil_mir_vreg_t result);

/* 1..32-bit integer to 64 bits, by sign or zero extension. */
bool anvil_wide_extend(anvil_mir_func_t *mir, anvil_mir_vreg_t src, bool sign_extend, bool is_unsigned,
                       anvil_wide_pair_t *out);

/* Low `bits` (1..32) of a 64-bit value. */
anvil_mir_vreg_t anvil_wide_truncate(anvil_mir_func_t *mir, anvil_wide_pair_t a, uint16_t bits, bool is_signed);

/* 64-bit integer <-> floating point through the run-time helpers. */
bool anvil_wide_to_fp(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_wide_pair_t a,
                      bool is_unsigned, uint16_t fp_bits, anvil_mir_vreg_t *out);
bool anvil_wide_from_fp(anvil_mir_func_t *mir, const anvil_wide_target_t *target, anvil_mir_vreg_t src,
                        bool is_unsigned, anvil_wide_pair_t *out);

#endif
