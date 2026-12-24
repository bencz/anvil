/*
 * ANVIL - Strength Reduction Pass
 * 
 * Replaces expensive operations with cheaper equivalents:
 * - Multiplication by power of 2 -> shift left
 * - Division by power of 2 -> shift right (unsigned) or special handling (signed)
 * - Modulo by power of 2 -> bitwise AND (unsigned)
 * - Division and modulo by other constants -> multiply-high by the
 *   reciprocal, where the target has it
 * - (x << k) | (x >> (width - k)) -> rotate left, where the target has it
 * - the bytes of a value reversed by shifts, masks and ORs -> byte swap,
 *   bytes loaded from consecutive addresses and ORed in place -> one load
 *   (and its byte swap in the order opposite to the target's), where the
 *   target takes integer accesses at any address,
 *   and the SWAR population count (pairs, nibbles, bytes summed by a
 *   multiply) -> CTPOP, where the target computes them without the
 *   generic sequence (anvil_bit_operation_native)
 * - a*b + c -> fused multiply-add, where the function permits contraction
 *   and the target has it
 * - x * 2.0 -> x + x for an IEEE scalar
 * - ext(a op b) -> ext(a) op ext(b) for a no-wrap add, sub or mul whose
 *   extension (sign for a signed type, zero for an unsigned one) is its
 *   only reader: the wide operation is exact as well, and the pieces it
 *   exposes (an invariant part of an index, an induction variable's own
 *   extension) are what loop passes and address modes take apart
 * - compares and extensions of exact truncations -> the wide values (the
 *   compares where the truncation then dies)
 * - gep p, x + c -> gep (gep p, c), x, and exact truncations out of GEP
 *   indices
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "anvil/anvil_analysis.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Create a constant for shift amount */
static anvil_value_t *make_shift_const(anvil_ctx_t *ctx, anvil_type_t *type,
                                       int shift)
{
    return anvil_opt_make_const_int(ctx, type, shift);
}

/* Create a mask constant for modulo (2^n - 1) */
static anvil_value_t *make_mask_const(anvil_ctx_t *ctx, anvil_type_t *type, int shift)
{
    return anvil_opt_make_const_int(ctx, type, (int64_t)anvil_opt_width_mask((unsigned)shift));
}

/* An exact division (no-wrap: no remainder) by a constant d = 2^k * o,
 * o odd: shift right by k (arithmetically for SDIV: the quotient's sign),
 * then multiply by o's inverse modulo 2^width. */
static bool reduce_exact_division(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_value_t *n = instr->operands[0], *divisor = instr->operands[1];
    anvil_type_t *type = n->type;
    unsigned bits = anvil_opt_int_width(n);
    if (!instr->no_wrap || divisor->kind != ANVIL_VAL_CONST_INT || bits < 8 || bits > 64)
        return false;
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t d = anvil_const_int_unsigned_value(divisor) & mask;
    bool is_signed = instr->op == ANVIL_OP_SDIV;
    /* Negative divisors keep the general forms. */
    if (d == 0 || (is_signed && (d & anvil_opt_sign_bit(bits))))
        return false;
    unsigned k = 0;
    while (!((d >> k) & 1))
        k++;
    uint64_t odd = d >> k;
    if (odd == 1 && k == 0)
        return false;
    uint64_t inverse = odd;  /* Newton: each step doubles the correct bits */
    for (int step = 0; step < 6; step++)
        inverse *= 2 - odd * inverse;
    inverse &= mask;
    anvil_value_t *value = n;
    anvil_instr_t *shift = NULL;
    if (k) {
        anvil_value_t *amount = make_shift_const(ctx, type, (int)k);
        if (!amount || !(shift = anvil_opt_make_binary(ctx, is_signed ? ANVIL_OP_SAR : ANVIL_OP_SHR, type, n, amount, "division.reduce")))
            return false;
    }
    anvil_value_t *factor = odd == 1 ? NULL : anvil_opt_make_const_int(ctx, type, (int64_t)inverse);
    if (odd != 1 && !factor)
        return false;
    if (shift) {
        if (odd == 1) {
            instr->op = shift->op;
            instr->operands[1] = shift->operands[1];
            instr->no_wrap = false;
            return true;
        }
        anvil_opt_insert_before(instr, shift);
        value = shift->result;
    }
    instr->op = ANVIL_OP_MUL;
    instr->operands[0] = value;
    instr->operands[1] = factor;
    instr->no_wrap = false;
    return true;
}

static bool reduce_signed_power(anvil_ctx_t *ctx, anvil_instr_t *instr, unsigned shift)
{
    anvil_value_t *value = instr->operands[0];
    anvil_type_t *type = value->type;
    unsigned width = anvil_type_bit_width(type);
    if (!shift || shift >= width - 1)
        return false;

    anvil_value_t *sign_shift = make_shift_const(ctx, type, (int)(width - 1));
    anvil_value_t *amount = make_shift_const(ctx, type, (int)shift);
    anvil_value_t *mask = make_mask_const(ctx, type, (int)shift);
    if (!sign_shift || !amount || !mask)
        return false;

    /* Bias only negative dividends, preserving C-style truncation toward zero.
     * All nodes are prepared before touching the existing instruction chain. */
    anvil_instr_t *sign = anvil_opt_make_binary(ctx, ANVIL_OP_SAR, type, value, sign_shift, "division.reduce");
    if (!sign)
        return false;

    anvil_instr_t *bias = anvil_opt_make_binary(ctx, ANVIL_OP_AND, type, sign->result, mask, "division.reduce");
    if (!bias)
        return false;

    anvil_instr_t *biased = anvil_opt_make_binary(ctx, ANVIL_OP_ADD, type, value, bias->result, "division.reduce");
    if (!biased)
        return false;

    /* The remainder subtracts the biased value with its low bits cleared
     * (the quotient shifted back). */
    anvil_instr_t *product = NULL;
    if (instr->op == ANVIL_OP_SMOD)
    {
        anvil_value_t *cleared = anvil_opt_make_const_int(ctx, type, (int64_t)(anvil_opt_width_mask(width) & ~anvil_opt_width_mask(shift)));
        product = cleared ? anvil_opt_make_binary(ctx, ANVIL_OP_AND, type, biased->result, cleared, "division.reduce") : NULL;
        if (!product)
            return false;
    }

    anvil_opt_insert_before(instr, sign);
    anvil_opt_insert_before(instr, bias);
    anvil_opt_insert_before(instr, biased);
    if (product)
    {
        anvil_opt_insert_before(instr, product);
        instr->op = ANVIL_OP_SUB;
        instr->operands[1] = product->result;
    }
    else
    {
        instr->op = ANVIL_OP_SAR;
        instr->operands[0] = biased->result;
        instr->operands[1] = amount;
    }

    return true;
}

/* Division by a constant d that is no power of two, as a multiply by its
 * scaled reciprocal (Granlund and Montgomery; the magic numbers are those
 * of Hacker's Delight 10-1 and 10-2 at the operand width N).  Unsigned:
 * q = UMULH(n, m) >> s or, when m needs N + 1 bits ("add"),
 * q = (((n - t) >> 1) + t) >> (s - 1) with t = UMULH(n, m). */
typedef struct {
    uint64_t multiplier;
    unsigned shift;
    bool add;
} division_magic_t;

static division_magic_t unsigned_magic(uint64_t d, unsigned bits)
{
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t signed_max = mask >> 1, signed_min = signed_max + 1;
    division_magic_t magic = {0};
    unsigned p = bits - 1;
    uint64_t q = signed_max / d, r = signed_max - q * d, scale = 0, delta;
    do {
        p++;
        scale = p == bits ? 1 : scale * 2;
        if (r + 1 >= d - r) {
            magic.add |= q >= signed_max;
            q = (2 * q + 1) & mask;
            r = 2 * r + 1 - d;
        } else {
            magic.add |= q >= signed_min;
            q = (2 * q) & mask;
            r = 2 * r + 1;
        }
        delta = d - 1 - r;
    } while (p < 2 * bits && scale < delta);
    magic.multiplier = (q + 1) & mask;
    magic.shift = p - bits;
    return magic;
}

/* Signed (|d| >= 2): q = SMULH(n, m), plus n when d > 0 and m reads
 * negative, minus n when d < 0 and m reads positive, shifted arithmetically
 * by s, plus one when negative (C truncates toward zero). */
static division_magic_t signed_magic(int64_t d, unsigned bits)
{
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t two = anvil_opt_sign_bit(bits);
    uint64_t ad = anvil_opt_magnitude(d);
    uint64_t t = two + (d < 0);
    uint64_t anc = t - 1 - t % ad;
    unsigned p = bits - 1;
    uint64_t q1 = two / anc, r1 = two - q1 * anc, q2 = two / ad, r2 = two - q2 * ad, delta;
    do {
        p++;
        q1 *= 2;
        r1 *= 2;
        if (r1 >= anc) {
            q1++;
            r1 -= anc;
        }
        q2 *= 2;
        r2 *= 2;
        if (r2 >= ad) {
            q2++;
            r2 -= ad;
        }
        delta = ad - r2;
    } while (q1 < delta || (q1 == delta && r1 == 0));
    division_magic_t magic = {.multiplier = (d < 0 ? 0 - (q2 + 1) : q2 + 1) & mask, .shift = p - bits};
    return magic;
}

enum { DIVISION_MAX_STEPS = 8 };

/* The steps of one rewrite, inserted together once all exist, at most
 * DIVISION_MAX_STEPS.  A plan (`plan`) records their operations only, for
 * the price, and builds nothing: its values stand for `placeholder`. */
typedef struct {
    anvil_ctx_t *ctx;
    anvil_type_t *type;
    bool plan;
    anvil_value_t *placeholder;
    anvil_op_t ops[DIVISION_MAX_STEPS];
    anvil_instr_t *steps[DIVISION_MAX_STEPS];
    size_t count;
} division_steps_t;

static anvil_value_t *division_record(division_steps_t *steps, anvil_op_t op, anvil_instr_t *step)
{
    if (!step)
        return NULL;
    steps->ops[steps->count] = op;
    steps->steps[steps->count++] = step;
    return step->result;
}

static anvil_value_t *division_step(division_steps_t *steps, anvil_op_t op, anvil_value_t *left, anvil_value_t *right)
{
    if (!left || !right || steps->count >= DIVISION_MAX_STEPS)
        return NULL;
    if (steps->plan) {
        steps->ops[steps->count++] = op;
        return steps->placeholder;
    }
    return division_record(steps, op, anvil_opt_make_binary(steps->ctx, op, steps->type, left, right, "division.reduce"));
}

static anvil_value_t *division_constant(division_steps_t *steps, uint64_t value)
{
    return steps->plan ? steps->placeholder : anvil_opt_make_const_int(steps->ctx, steps->type, (int64_t)value);
}

static anvil_value_t *division_cast(division_steps_t *steps, anvil_op_t op, anvil_type_t *type, anvil_value_t *value)
{
    if (!value || steps->count >= DIVISION_MAX_STEPS)
        return NULL;
    if (steps->plan) {
        steps->ops[steps->count++] = op;
        return steps->placeholder;
    }
    return division_record(steps, op, anvil_opt_make_instr(steps->ctx, op, type, value, NULL, "division.reduce"));
}

static bool same_division(const anvil_instr_t *candidate, anvil_op_t division, const anvil_value_t *a, const anvil_value_t *b)
{
    return candidate->op == division && candidate->num_operands == 2 && candidate->operands[0] == a && anvil_opt_same_operand(candidate->operands[1], b) &&
           candidate->result;
}

/* The function's remainders by a constant as the pass found them, by their
 * dividend's id: a quotient looks its remainder up there.  A remainder the
 * pass reduces since still counts: the quotient's reciprocal steps are its
 * own, shared. */
typedef struct {
    uint32_t key;
    anvil_op_t op;
    const anvil_value_t *dividend, *divisor;
    const anvil_block_t *block;
} division_remainder_t;

typedef struct {
    division_remainder_t *entries;
    size_t count;
} division_remainders_t;

static int compare_remainder_keys(const void *a, const void *b)
{
    uint32_t left = ((const division_remainder_t *)a)->key, right = ((const division_remainder_t *)b)->key;
    return left < right ? -1 : left > right;
}

static bool is_constant_remainder(const anvil_instr_t *instr)
{
    return (instr->op == ANVIL_OP_SMOD || instr->op == ANVIL_OP_UMOD) && instr->num_operands == 2 && instr->operands[1]->kind == ANVIL_VAL_CONST_INT &&
           instr->result;
}

static bool collect_remainders(anvil_ctx_t *ctx, anvil_func_t *func, division_remainders_t *remainders)
{
    size_t count = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            count += is_constant_remainder(instr);
    }
    remainders->entries = NULL;
    remainders->count = 0;
    if (!count)
        return true;
    remainders->entries = anvil_ctx_calloc(ctx, count, sizeof(*remainders->entries));
    if (!remainders->entries)
        return false;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (is_constant_remainder(instr))
                remainders->entries[remainders->count++] =
                    (division_remainder_t){instr->operands[0]->id, instr->op, instr->operands[0], instr->operands[1], instr->parent};
        }
    }
    qsort(remainders->entries, remainders->count, sizeof(*remainders->entries), compare_remainder_keys);
    return true;
}

/* Whether quotient `instr` (a / b) had a remainder a % b in its block. */
static bool has_remainder(const division_remainders_t *remainders, const anvil_instr_t *instr)
{
    anvil_op_t remainder = instr->op == ANVIL_OP_SDIV ? ANVIL_OP_SMOD : ANVIL_OP_UMOD;
    uint32_t key = instr->operands[0]->id;
    size_t low = 0, high = remainders->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (remainders->entries[middle].key < key)
            low = middle + 1;
        else
            high = middle;
    }
    for (size_t index = low; index < remainders->count && remainders->entries[index].key == key; index++) {
        const division_remainder_t *entry = &remainders->entries[index];
        if (entry->op == remainder && entry->dividend == instr->operands[0] && anvil_opt_same_operand(entry->divisor, instr->operands[1]) &&
            entry->block == instr->parent)
            return true;
    }
    return false;
}

/* The reciprocal's steps in the cost hook's units: a multiply (high half
 * or whole) at the target's price for the multiply-high, a cast nothing,
 * any other step one, and one for the multiplier constant. */
static unsigned division_steps_cost(const division_steps_t *steps, unsigned multiply)
{
    unsigned cost = 1;
    for (size_t index = 0; index < steps->count; index++) {
        anvil_op_t op = steps->ops[index];
        cost += op == ANVIL_OP_SMULH || op == ANVIL_OP_UMULH || op == ANVIL_OP_MUL ? multiply : op == ANVIL_OP_ZEXT || op == ANVIL_OP_TRUNC ? 0 : 1;
    }
    return cost;
}

/* The reciprocal's steps of n / d (and of q * d for a remainder) into
 * `steps`, d the constant `divisor` (its `bits` read as unsigned, `d`, and
 * as signed, `signed_d`): the last value, or NULL. */
static anvil_value_t *division_sequence(division_steps_t *steps, anvil_value_t *n, anvil_value_t *divisor, uint64_t d, int64_t signed_d, bool is_signed,
                                        bool remainder, unsigned bits)
{
    anvil_ctx_t *ctx = steps->ctx;
    anvil_type_t *type = steps->type;
    uint64_t sign = anvil_opt_sign_bit(bits);
    anvil_value_t *q;
    if (is_signed) {
        division_magic_t magic = signed_magic(signed_d, bits);
        bool negative = (magic.multiplier & sign) != 0;
        q = division_step(steps, ANVIL_OP_SMULH, n, division_constant(steps, magic.multiplier));
        if (signed_d > 0 && negative)
            q = division_step(steps, ANVIL_OP_ADD, q, n);
        else if (signed_d < 0 && !negative)
            q = division_step(steps, ANVIL_OP_SUB, q, n);
        if (magic.shift)
            q = division_step(steps, ANVIL_OP_SAR, q, division_constant(steps, magic.shift));
        q = division_step(steps, ANVIL_OP_ADD, q, division_step(steps, ANVIL_OP_SHR, q, division_constant(steps, bits - 1)));
    } else {
        division_magic_t magic = unsigned_magic(d, bits);
        /* A multiplier below 2^bits where words widen for nothing in a
         * register twice as wide: one widened product and one shift by
         * bits + s (no high-half multiply, no second shift). */
        const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
        anvil_type_t *wide = arch && arch->narrow_results_zero_extended && !magic.add && anvil_opt_word_bits(ctx) >= 2 * bits && bits <= 32
                                 ? anvil_type_u64(ctx)
                                 : NULL;
        if (wide) {
            anvil_value_t *widened = division_cast(steps, ANVIL_OP_ZEXT, wide, n);
            steps->type = wide;
            anvil_value_t *product = division_step(steps, ANVIL_OP_MUL, widened, division_constant(steps, magic.multiplier));
            anvil_value_t *shifted = division_step(steps, ANVIL_OP_SHR, product, division_constant(steps, bits + magic.shift));
            steps->type = type;
            q = division_cast(steps, ANVIL_OP_TRUNC, type, shifted);
        } else {
            anvil_value_t *t = division_step(steps, ANVIL_OP_UMULH, n, division_constant(steps, magic.multiplier));
            q = t;
            if (magic.add) {
                q = division_step(steps, ANVIL_OP_SUB, n, t);
                q = division_step(steps, ANVIL_OP_SHR, q, division_constant(steps, 1));
                q = division_step(steps, ANVIL_OP_ADD, q, t);
                if (magic.shift > 1)
                    q = division_step(steps, ANVIL_OP_SHR, q, division_constant(steps, magic.shift - 1));
            } else if (magic.shift) {
                q = division_step(steps, ANVIL_OP_SHR, q, division_constant(steps, magic.shift));
            }
        }
    }
    /* A remainder is n - q * d. */
    return remainder ? division_step(steps, ANVIL_OP_MUL, q, divisor) : q;
}

/* n / d or n % d by a constant d through the reciprocal, where the target
 * prices the high half of a product and the steps cost less than its
 * division (anvil_ctx_division_cost; unknown: always), priced from a plan
 * before anything is built.  A quotient whose remainder is in its block is
 * weighed as that remainder, which computes the quotient too (one division
 * gives both, and the reciprocal's quotient steps are shared), so the two
 * decide alike in either order. */
static bool reduce_constant_division(anvil_ctx_t *ctx, const division_remainders_t *remainders, anvil_instr_t *instr)
{
    anvil_value_t *n = instr->operands[0];
    anvil_type_t *type = n->type;
    bool is_signed = instr->op == ANVIL_OP_SDIV || instr->op == ANVIL_OP_SMOD;
    bool remainder = instr->op == ANVIL_OP_SMOD || instr->op == ANVIL_OP_UMOD;
    unsigned bits = type ? anvil_type_bit_width(type) : 0;
    if (!type || type->kind == ANVIL_TYPE_VECTOR || instr->operands[1]->kind != ANVIL_VAL_CONST_INT || bits < 8 || bits > 64)
        return false;
    unsigned multiply = anvil_vector_shape_cost(ctx, is_signed ? ANVIL_OP_SMULH : ANVIL_OP_UMULH, type, ANVIL_VECTOR_SHAPE_SCALAR);
    if (!multiply)
        return false;
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t d = anvil_const_int_unsigned_value(instr->operands[1]) & mask;
    int64_t signed_d = anvil_opt_sign_extend(d, bits);
    if (is_signed ? signed_d >= -1 && signed_d <= 1 : d <= 1)
        return false;

    division_steps_t plan = {.ctx = ctx, .type = type, .plan = true, .placeholder = n};
    if (!division_sequence(&plan, n, instr->operands[1], d, signed_d, is_signed, remainder, bits) || !plan.count)
        return false;
    bool paired = !remainder && has_remainder(remainders, instr);
    unsigned reciprocal = division_steps_cost(&plan, multiply) + (remainder ? 1 : paired ? multiply + 1 : 0);
    anvil_op_t weighed = remainder || paired ? (is_signed ? ANVIL_OP_SMOD : ANVIL_OP_UMOD) : instr->op;
    unsigned division = anvil_ctx_division_cost(ctx, weighed, type);
    if (division && division <= reciprocal)
        return false;

    division_steps_t steps = {.ctx = ctx, .type = type};
    anvil_value_t *product = division_sequence(&steps, n, instr->operands[1], d, signed_d, is_signed, remainder, bits);
    if (!product || !steps.count)
        return false;
    /* The last step becomes `instr` itself (a truncation, of one operand,
     * for a widened quotient). */
    anvil_instr_t *last = remainder ? NULL : steps.steps[--steps.count];
    for (size_t index = 0; index < steps.count; index++)
        anvil_opt_insert_before(instr, steps.steps[index]);
    instr->op = remainder ? ANVIL_OP_SUB : last->op;
    instr->num_operands = remainder ? 2 : last->num_operands;
    instr->operands[0] = remainder ? n : last->operands[0];
    if (instr->num_operands == 2)
        instr->operands[1] = remainder ? product : last->operands[1];
    return true;
}

/* a % b with q = a / b in the same block (a divisor not constant, which
 * the magic numbers serve): a - q * b, one division for both.  A division
 * after the remainder, with no call between (which might not return),
 * moves up before it: the remainder traps for the same divisors. */
static bool reuse_quotient(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_value_t *a = instr->operands[0], *b = instr->operands[1];
    anvil_op_t division = instr->op == ANVIL_OP_SMOD ? ANVIL_OP_SDIV : ANVIL_OP_UDIV;
    if (b->kind == ANVIL_VAL_CONST_INT || !instr->result || !instr->result->type || instr->result->type->kind == ANVIL_TYPE_VECTOR)
        return false;
    anvil_instr_t *quotient = instr->prev;
    while (quotient && !same_division(quotient, division, a, b))
        quotient = quotient->prev;
    bool later = false;
    for (anvil_instr_t *next = instr->next; !quotient && next && next->op != ANVIL_OP_CALL; next = next->next) {
        if (same_division(next, division, a, b)) {
            quotient = next;
            later = true;
        }
    }
    anvil_instr_t *product = quotient ? anvil_opt_make_instr(ctx, ANVIL_OP_MUL, instr->result->type, quotient->result, b, "quotient.times") : NULL;
    if (!product)
        return false;
    if (later) {
        anvil_opt_erase_instr(quotient);
        anvil_opt_insert_before(instr, quotient);
    }
    anvil_opt_insert_before(instr, product);
    instr->op = ANVIL_OP_SUB;
    instr->no_wrap = false;
    instr->operands[1] = product->result;
    return true;
}

/* (x << a) | (x >> b), the shift right logical, with a + b the width (two
 * constants) or b = width - a: a rotate left by a, where the target has
 * one.  The shifts stay for any other reader. */
static bool reduce_rotate(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_type_t *type = instr->result ? instr->result->type : NULL;
    unsigned bits = type ? anvil_type_bit_width(type) : 0;
    if (!type || type->kind == ANVIL_TYPE_VECTOR || !anvil_type_is_integer(type) || bits < 8 || bits > 64 || instr->num_operands != 2 ||
        !anvil_vector_shape_cost(ctx, ANVIL_OP_ROTL, type, ANVIL_VECTOR_SHAPE_SCALAR))
        return false;
    for (int side = 0; side < 2; side++) {
        const anvil_value_t *left = instr->operands[side], *right = instr->operands[1 - side];
        if (left->kind != ANVIL_VAL_INSTR || right->kind != ANVIL_VAL_INSTR || left->data.instr->op != ANVIL_OP_SHL ||
            right->data.instr->op != ANVIL_OP_SHR || left->data.instr->operands[0] != right->data.instr->operands[0])
            continue;
        anvil_value_t *a = left->data.instr->operands[1], *b = right->data.instr->operands[1];
        bool constants = a->kind == ANVIL_VAL_CONST_INT && b->kind == ANVIL_VAL_CONST_INT &&
                         anvil_const_int_unsigned_value(a) + anvil_const_int_unsigned_value(b) == bits && anvil_const_int_unsigned_value(a) < bits;
        const anvil_instr_t *difference = b->kind == ANVIL_VAL_INSTR ? b->data.instr : NULL;
        bool complement = difference && difference->op == ANVIL_OP_SUB && difference->operands[1] == a &&
                          difference->operands[0]->kind == ANVIL_VAL_CONST_INT && anvil_const_int_unsigned_value(difference->operands[0]) == bits;
        if (!constants && !complement)
            continue;
        instr->op = ANVIL_OP_ROTL;
        instr->operands[0] = left->data.instr->operands[0];
        instr->operands[1] = a;
        return true;
    }
    return false;
}

/* A byte of a value made of other values' bytes (byte_sources) that is
 * zero; the values whose bytes it takes, at most BYTE_LEAVES; the widest
 * value followed, in bytes. */
enum { BYTE_ZERO = 0xff, BYTE_SEARCH_DEPTH = 12, BYTE_LEAVES = 8, BYTE_WIDEST = 8 };

typedef struct {
    const anvil_value_t *values[BYTE_LEAVES];
    unsigned count;
} byte_leaves_t;

/* A map entry: byte `byte` of leaf `leaf` (below BYTE_ZERO). */
static uint8_t byte_of(unsigned leaf, unsigned byte)
{
    return (uint8_t)(leaf * BYTE_WIDEST + byte);
}

/* The leaf and the byte of a map entry (byte_of). */
static unsigned byte_leaf(uint8_t entry)
{
    return entry / BYTE_WIDEST;
}

static unsigned byte_index(uint8_t entry)
{
    return entry % BYTE_WIDEST;
}

/* The bytes of integer `value` (at most 8), least significant first, as
 * bytes of the leaf values (leaves: in the order first met) or zero,
 * through what byte swaps and byte assembly are written with: shifts by
 * whole bytes, masks of whole bytes, ORs of disjoint bytes, zero
 * extensions, truncations and integer reinterpretations.  Any other value
 * is a leaf of its own bytes. */
static bool byte_sources(const anvil_value_t *value, unsigned depth, byte_leaves_t *leaves, uint8_t map[BYTE_WIDEST])
{
    unsigned bytes = (unsigned)value->type->size;
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR && depth ? value->data.instr : NULL;
    uint8_t inner[BYTE_WIDEST], other[BYTE_WIDEST];
    switch (instr ? instr->op : ANVIL_OP_NOP) {
    case ANVIL_OP_SHL:
    case ANVIL_OP_SHR: {
        anvil_value_t *amount = instr->operands[1];
        uint64_t count = anvil_const_int_unsigned_value(amount);
        if (amount->kind != ANVIL_VAL_CONST_INT || count % 8 || count >= bytes * 8u)
            break;
        if (!byte_sources(instr->operands[0], depth - 1, leaves, inner))
            return false;
        unsigned shift = (unsigned)count / 8;
        for (unsigned i = 0; i < bytes; i++)
            map[i] = instr->op == ANVIL_OP_SHL ? (i >= shift ? inner[i - shift] : BYTE_ZERO) : (i + shift < bytes ? inner[i + shift] : BYTE_ZERO);
        return true;
    }
    case ANVIL_OP_AND: {
        int side = instr->operands[1]->kind == ANVIL_VAL_CONST_INT ? 1 : instr->operands[0]->kind == ANVIL_VAL_CONST_INT ? 0 : -1;
        uint64_t mask = side < 0 ? 0 : anvil_const_int_unsigned_value(instr->operands[side]);
        bool whole = side >= 0;
        for (unsigned i = 0; i < bytes && whole; i++)
            whole = ((mask >> (8 * i)) & 0xff) == 0 || ((mask >> (8 * i)) & 0xff) == 0xff;
        if (!whole)
            break;
        if (!byte_sources(instr->operands[1 - side], depth - 1, leaves, inner))
            return false;
        for (unsigned i = 0; i < bytes; i++)
            map[i] = (mask >> (8 * i)) & 0xff ? inner[i] : BYTE_ZERO;
        return true;
    }
    case ANVIL_OP_OR:
        if (!byte_sources(instr->operands[0], depth - 1, leaves, inner) || !byte_sources(instr->operands[1], depth - 1, leaves, other))
            return false;
        for (unsigned i = 0; i < bytes; i++) {
            if (inner[i] != BYTE_ZERO && other[i] != BYTE_ZERO)
                return false;
            map[i] = inner[i] == BYTE_ZERO ? other[i] : inner[i];
        }
        return true;
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_TRUNC:
    case ANVIL_OP_BITCAST: {
        const anvil_value_t *operand = instr->operands[0];
        unsigned narrow = (unsigned)operand->type->size;
        if (!anvil_type_is_integer(operand->type) || operand->type->kind == ANVIL_TYPE_I1 || narrow > BYTE_WIDEST)
            break;
        if (!byte_sources(operand, depth - 1, leaves, inner))
            return false;
        for (unsigned i = 0; i < bytes; i++)
            map[i] = i < narrow ? inner[i] : BYTE_ZERO;
        return true;
    }
    default:
        break;
    }
    unsigned leaf = 0;
    while (leaf < leaves->count && leaves->values[leaf] != value)
        leaf++;
    if (leaf == leaves->count) {
        if (leaves->count == BYTE_LEAVES)
            return false;
        leaves->values[leaves->count++] = value;
    }
    for (unsigned i = 0; i < bytes; i++)
        map[i] = byte_of(leaf, i);
    return true;
}

/* Rewrites `instr` in place as the single-operand `op` of `operand`. */
static void become_unary(anvil_instr_t *instr, anvil_op_t op, anvil_value_t *operand)
{
    instr->op = op;
    instr->no_wrap = false;
    instr->num_operands = 1;
    instr->operands[0] = operand;
}

/* `instr` (2 to 8 bytes) as the low `*bytes` bytes of its leaves, zero
 * above them; false when another byte reads nothing or the bytes do not
 * end at a power of two. */
static bool assembled_bytes(const anvil_instr_t *instr, byte_leaves_t *leaves, uint8_t map[BYTE_WIDEST], unsigned *bytes)
{
    anvil_type_t *type = instr->result ? instr->result->type : NULL;
    if (!type || !anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_I1 || type->size < 2 || type->size > BYTE_WIDEST)
        return false;
    *leaves = (byte_leaves_t){{NULL}, 0};
    if (!byte_sources(instr->result, BYTE_SEARCH_DEPTH, leaves, map) || leaves->values[0] == instr->result)
        return false;
    unsigned low = 0;
    while (low < type->size && map[low] != BYTE_ZERO)
        low++;
    for (unsigned i = low; i < type->size; i++)
        if (map[i] != BYTE_ZERO)
            return false;
    *bytes = low;
    return low == 2 || low == 4 || low == 8;
}

/* Rewrites `instr` in place as the zero extension of `value`, narrower
 * than its result, or its reinterpretation as the result's type. */
static void become_extension(anvil_instr_t *instr, anvil_value_t *value)
{
    become_unary(instr, value->type->size == instr->result->type->size ? ANVIL_OP_BITCAST : ANVIL_OP_ZEXT, value);
}

/* An OR or truncation whose bytes are those of one 2-, 4- or 8-byte value
 * in reverse order, zero above them: that value's BSWAP (extended or
 * reinterpreted to the result's type). */
static bool reduce_byte_swap(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    byte_leaves_t leaves;
    uint8_t map[BYTE_WIDEST];
    unsigned bytes;
    if (!assembled_bytes(instr, &leaves, map, &bytes) || leaves.count != 1)
        return false;
    const anvil_value_t *source = leaves.values[0];
    if (!anvil_type_is_integer(source->type) || source->type->size != bytes || !anvil_bit_operation_native(ctx, ANVIL_OP_BSWAP, bytes * 8))
        return false;
    for (unsigned i = 0; i < bytes; i++) {
        if (map[i] != byte_of(0, bytes - 1 - i))
            return false;
    }
    anvil_value_t *swapped = (anvil_value_t *)source;
    anvil_type_t *type = instr->result->type;
    if (!anvil_types_equal(source->type, type)) {
        anvil_instr_t *swap = anvil_opt_make_instr(ctx, ANVIL_OP_BSWAP, source->type, swapped, NULL, "bswap");
        if (!swap)
            return false;
        anvil_opt_insert_before(instr, swap);
        become_extension(instr, swap->result);
        return true;
    }
    become_unary(instr, ANVIL_OP_BSWAP, swapped);
    return true;
}

/* Whether `leaf` is a plain load in `instr`'s block of an integer of 1, 2
 * or 4 bytes, its address `*address`. */
static bool byte_load(const anvil_value_t *leaf, const anvil_instr_t *instr, anvil_memory_address_t *address)
{
    const anvil_instr_t *load = leaf->kind == ANVIL_VAL_INSTR ? leaf->data.instr : NULL;
    if (!load || load->op != ANVIL_OP_LOAD || load->parent != instr->parent || load->memory_access.is_volatile || load->num_operands != 1)
        return false;
    anvil_type_t *type = leaf->type;
    if (!anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_I1 || (type->size != 1 && type->size != 2 && type->size != 4))
        return false;
    return anvil_memory_indexed_offset(load->operands[0], address);
}

/* Erases `value` when nothing reads it (`readers`, a snapshot from before
 * the rewrites: an instruction they add reads only values they add or the
 * loads' addresses, never one erased here), an instruction byte_sources
 * reads through or one of the `count` loads in `covered`, and then what it
 * read the same way (a covered load's bytes are read by the load replacing
 * them, so it may go even where it could fault). */
static void erase_unread_bytes(const anvil_def_use_t *readers, anvil_value_t *value, const anvil_value_t *const *covered, unsigned count, unsigned depth)
{
    anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!instr || !instr->parent || !depth || anvil_def_use_still_read(readers, value))
        return;
    bool through = instr->op == ANVIL_OP_OR || instr->op == ANVIL_OP_SHL || instr->op == ANVIL_OP_SHR || instr->op == ANVIL_OP_AND ||
                   instr->op == ANVIL_OP_ZEXT || instr->op == ANVIL_OP_TRUNC || instr->op == ANVIL_OP_BITCAST;
    bool load = false;
    for (unsigned c = 0; c < count; c++)
        load |= covered[c] == value;
    if (!through && !load)
        return;
    anvil_value_t *operands[2] = {instr->operands[0], instr->num_operands > 1 ? instr->operands[1] : NULL};
    anvil_opt_erase_instr(instr);
    for (unsigned o = 0; through && o < 2; o++)
        if (operands[o])
            erase_unread_bytes(readers, operands[o], covered, count, depth - 1);
}

/* Whether nothing from the first of the leaf loads to `instr`, in their
 * block, may change memory (anvil_opt_may_change_memory). */
static bool loads_unchanged(const anvil_instr_t *instr, const byte_leaves_t *leaves)
{
    unsigned found = 0;
    for (const anvil_instr_t *at = instr->prev; at && found < leaves->count; at = at->prev) {
        for (unsigned leaf = 0; leaf < leaves->count; leaf++)
            found += leaves->values[leaf] == at->result;
        if (found < leaves->count && anvil_opt_may_change_memory(at))
            return false;
    }
    return found == leaves->count;
}

/* An OR whose low 2, 4 or 8 bytes are bytes loaded from consecutive
 * addresses, each once, zero above them (p[0] | p[1] << 8 ..., in either
 * order): one load of the whole, where the target takes integer accesses
 * at any address (no anvil_arch_info_t.aligned_access_bytes for the CPU); in the
 * order opposite to the target's, the load's BSWAP where native (which
 * the targets lower as a byte-reversed access where they have one). */
static anvil_pass_result_t reduce_load_combine(anvil_ctx_t *ctx, anvil_instr_t *instr, anvil_def_use_t *readers, bool *built)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    byte_leaves_t leaves;
    uint8_t map[BYTE_WIDEST];
    unsigned bytes;
    if (!arch || arch->aligned_access_bytes || !assembled_bytes(instr, &leaves, map, &bytes) || leaves.count < 2)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_memory_address_t addresses[BYTE_LEAVES];
    for (unsigned leaf = 0; leaf < leaves.count; leaf++) {
        if (!byte_load(leaves.values[leaf], instr, &addresses[leaf]) || addresses[leaf].root != addresses[0].root ||
            addresses[leaf].index != addresses[0].index || addresses[leaf].scale != addresses[0].scale)
            return ANVIL_PASS_RUN_UNCHANGED;
    }
    bool big = arch->endian == ANVIL_ENDIAN_BIG;
    int64_t at[BYTE_WIDEST] = {0};
    for (unsigned i = 0; i < bytes; i++) {
        unsigned leaf = byte_leaf(map[i]), byte = byte_index(map[i]);
        unsigned size = (unsigned)leaves.values[leaf]->type->size;
        at[i] = addresses[leaf].offset + (int64_t)(big ? size - 1 - byte : byte);
    }
    bool ascending = true, descending = true;
    for (unsigned i = 1; i < bytes; i++) {
        ascending &= at[i] == at[0] + (int64_t)i;
        descending &= at[i] == at[0] - (int64_t)i;
    }
    if (!ascending && !descending)
        return ANVIL_PASS_RUN_UNCHANGED;
    int64_t lowest = ascending ? at[0] : at[bytes - 1];
    unsigned first = 0;
    while (first < leaves.count && addresses[first].offset != lowest)
        first++;
    /* Little-endian order (the least significant byte lowest) is the
     * target's own on a little-endian one. */
    bool swap = ascending == big;
    /* The result's type, or an unsigned one its zero extension reads. */
    anvil_type_t *wide = bytes == instr->result->type->size ? instr->result->type : anvil_type_int_of_width(ctx, bytes * 8, false);
    if (first == leaves.count || !wide || (swap && !anvil_bit_operation_native(ctx, ANVIL_OP_BSWAP, bytes * 8)) || !loads_unchanged(instr, &leaves))
        return ANVIL_PASS_RUN_UNCHANGED;
    /* The loads every byte of which the new load reads. */
    const anvil_value_t *covered[BYTE_LEAVES];
    unsigned count = 0;
    for (unsigned leaf = 0; leaf < leaves.count; leaf++) {
        unsigned used = 0;
        for (unsigned i = 0; i < bytes; i++)
            used += byte_leaf(map[i]) == leaf;
        if (used == leaves.values[leaf]->type->size)
            covered[count++] = leaves.values[leaf];
    }
    anvil_value_t *read[2] = {instr->operands[0], instr->operands[1]};
    anvil_value_t *address = leaves.values[first]->data.instr->operands[0];
    anvil_type_t *pointer_type = anvil_type_ptr(ctx, wide);
    if (!pointer_type)
        return ANVIL_PASS_RUN_ERROR;
    bool whole = anvil_types_equal(wide, instr->result->type), cast_needed = !anvil_types_equal(address->type, pointer_type);
    anvil_instr_t *cast = cast_needed ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, pointer_type, address, NULL, "combined.address") : NULL;
    anvil_value_t *pointer = cast ? cast->result : address;
    /* The OR itself becomes the load when nothing follows it. */
    anvil_instr_t *load = !whole || swap ? anvil_opt_make_instr(ctx, ANVIL_OP_LOAD, wide, pointer, NULL, "combined") : NULL;
    anvil_instr_t *reversed = load && swap && !whole ? anvil_opt_make_instr(ctx, ANVIL_OP_BSWAP, wide, load->result, NULL, "combined.swap") : NULL;
    if ((cast_needed && !cast) || ((!whole || swap) && !load) || (swap && !whole && !reversed))
        return ANVIL_PASS_RUN_ERROR;
    if (!*built && !(*built = anvil_def_use_build(instr->parent->parent, readers)))
        return ANVIL_PASS_RUN_ERROR;
    if (cast)
        anvil_opt_insert_before(instr, cast);
    if (!load) {
        instr->memory_access = (anvil_memory_access_t){0};
        become_unary(instr, ANVIL_OP_LOAD, pointer);
    } else {
        anvil_opt_insert_before(instr, load);
        if (reversed)
            anvil_opt_insert_before(instr, reversed);
        if (whole)
            become_unary(instr, ANVIL_OP_BSWAP, load->result);
        else
            become_extension(instr, reversed ? reversed->result : load->result);
    }
    for (unsigned o = 0; o < 2; o++)
        erase_unread_bytes(readers, read[o], covered, count, BYTE_SEARCH_DEPTH);
    return ANVIL_PASS_RUN_CHANGED;
}

/* reduce_load_combine over `func`, each block from its end: the widest
 * assembly is met before the narrower ones inside it, which it erases.
 * The readers are built at the first rewrite. */
static anvil_pass_result_t combine_loads(anvil_func_t *func, anvil_ctx_t *ctx)
{
    anvil_def_use_t readers;
    bool built = false;
    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    for (anvil_block_t *block = func->blocks; block && result != ANVIL_PASS_RUN_ERROR; block = block->next)
        for (anvil_instr_t *instr = block->last; instr && result != ANVIL_PASS_RUN_ERROR; instr = instr->prev) {
            anvil_pass_result_t combined = instr->op == ANVIL_OP_OR ? reduce_load_combine(ctx, instr, &readers, &built) : ANVIL_PASS_RUN_UNCHANGED;
            if (combined != ANVIL_PASS_RUN_UNCHANGED)
                result = combined;
        }
    if (built)
        anvil_def_use_destroy(&readers);
    return result;
}

/* `value` as op(a, `constant`), the constant on either side of a
 * commutative op: a, else NULL. */
static anvil_value_t *with_constant(const anvil_value_t *value, anvil_op_t op, uint64_t constant)
{
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!instr || instr->op != op || instr->num_operands != 2)
        return NULL;
    for (int side = 1; side >= (anvil_opt_commutative(op) ? 0 : 1); side--) {
        if (instr->operands[side]->kind == ANVIL_VAL_CONST_INT && anvil_const_int_unsigned_value(instr->operands[side]) == constant)
            return instr->operands[1 - side];
    }
    return NULL;
}

/* (t * 0x0101...) >> (width - 8) of the SWAR population count of x: t the
 * bytes' counts (u + (u >> 4)) & 0x0f0f..., u the nibbles' (v & 0x3333...)
 * + ((v >> 2) & 0x3333...), v the pairs' x - ((x >> 1) & 0x5555...), each
 * sum and mask in either order: CTPOP of x. */
static bool reduce_population(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    unsigned bits = anvil_opt_int_width(instr->result);
    if ((bits != 32 && bits != 64) || !anvil_opt_is_int_constant(instr->operands[1], bits - 8))
        return false;
    anvil_value_t *bytes = with_constant(instr->operands[0], ANVIL_OP_MUL, anvil_repeated_pattern(0x01, 8, bits));
    anvil_value_t *sum = bytes ? with_constant(bytes, ANVIL_OP_AND, anvil_repeated_pattern(0x0f, 8, bits)) : NULL;
    const anvil_instr_t *add = sum && sum->kind == ANVIL_VAL_INSTR && sum->data.instr->op == ANVIL_OP_ADD ? sum->data.instr : NULL;
    anvil_value_t *nibbles = NULL;
    for (int side = 0; add && side < 2 && !nibbles; side++)
        nibbles = with_constant(add->operands[1 - side], ANVIL_OP_SHR, 4) == add->operands[side] ? add->operands[side] : NULL;
    add = nibbles && nibbles->kind == ANVIL_VAL_INSTR && nibbles->data.instr->op == ANVIL_OP_ADD ? nibbles->data.instr : NULL;
    anvil_value_t *pairs = NULL;
    for (int side = 0; add && side < 2 && !pairs; side++) {
        uint64_t mask = anvil_repeated_pattern(0x3, 4, bits);
        anvil_value_t *low = with_constant(add->operands[side], ANVIL_OP_AND, mask), *high = with_constant(add->operands[1 - side], ANVIL_OP_AND, mask);
        pairs = low && high && with_constant(high, ANVIL_OP_SHR, 2) == low ? low : NULL;
    }
    const anvil_instr_t *difference = pairs && pairs->kind == ANVIL_VAL_INSTR && pairs->data.instr->op == ANVIL_OP_SUB ? pairs->data.instr : NULL;
    anvil_value_t *x = difference ? difference->operands[0] : NULL;
    anvil_value_t *halves = difference ? with_constant(difference->operands[1], ANVIL_OP_AND, anvil_repeated_pattern(0x5, 4, bits)) : NULL;
    if (!x || !halves || with_constant(halves, ANVIL_OP_SHR, 1) != x || !anvil_types_equal(x->type, instr->result->type) ||
        !anvil_bit_operation_native(ctx, ANVIL_OP_CTPOP, bits))
        return false;
    become_unary(instr, ANVIL_OP_CTPOP, x);
    return true;
}

/* The product operand of fadd(fmul(a, b), c) (either order) used only
 * there, where the target has FMA for the type: 0 or 1, or -1. */
static int contractible_side(anvil_ctx_t *ctx, const anvil_def_use_t *uses, const anvil_instr_t *add)
{
    anvil_type_t *type = add->result->type;
    anvil_vector_shape_t shape = type->kind == ANVIL_TYPE_VECTOR ? ANVIL_VECTOR_SHAPE_LANES : ANVIL_VECTOR_SHAPE_SCALAR;
    if (add->num_operands != 2 || !anvil_vector_shape_cost(ctx, ANVIL_OP_FMA, type, shape))
        return -1;
    for (int side = 0; side < 2; side++) {
        const anvil_value_t *product = add->operands[side];
        if (product->kind != ANVIL_VAL_INSTR || product->data.instr->op != ANVIL_OP_FMUL || product->data.instr->num_operands != 2)
            continue;
        if (anvil_def_use_count(uses, product) == 1)
            return side;
    }
    return -1;
}

/* x * 2.0 (either order, a splat of it for vectors) into x + x: in IEEE
 * arithmetic both round the exact 2x the same way in every rounding mode,
 * overflow alike, keep the sign of a zero and return a NaN operand
 * quieted, so the sum is the same value with the same exceptions, and
 * needs no constant.  Not under another format (the S/370 hexadecimal one
 * truncates). */
static bool reduce_doubling(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_type_t *type = instr->result ? instr->result->type : NULL;
    bool vector = type && type->kind == ANVIL_TYPE_VECTOR;
    anvil_type_t *element = vector ? type->data.vector.element : type;
    if (instr->op != ANVIL_OP_FMUL || instr->num_operands != 2 || !element || (element->kind != ANVIL_TYPE_F32 && element->kind != ANVIL_TYPE_F64) ||
        !anvil_fp_format_is_ieee(anvil_ctx_get_fp_format(ctx)) || (vector && !anvil_vector_shape_cost(ctx, ANVIL_OP_FADD, type, ANVIL_VECTOR_SHAPE_LANES)))
        return false;
    for (int side = 0; side < 2; side++) {
        const anvil_value_t *factor = instr->operands[side];
        if (vector)
            factor = factor->kind == ANVIL_VAL_INSTR && factor->data.instr->op == ANVIL_OP_SPLAT && factor->data.instr->num_operands == 1
                         ? factor->data.instr->operands[0]
                         : NULL;
        if (factor && anvil_opt_is_const_float(factor) && anvil_opt_get_const_float(factor) == 2.0) {
            anvil_value_t *other = instr->operands[1 - side];
            instr->op = ANVIL_OP_FADD;
            instr->operands[0] = other;
            instr->operands[1] = other;
            return true;
        }
    }
    return false;
}

/* fadd(fmul(a, b), c) into fma(a, b, c); the product goes away. */
static bool contract(anvil_instr_t *add, int side)
{
    anvil_instr_t *multiply = add->operands[side]->data.instr;
    anvil_value_t *addend = add->operands[1 - side];
    if (!anvil_instr_reserve_operands(add, 3))
        return false;
    add->op = ANVIL_OP_FMA;
    add->no_wrap = false;
    add->operands[0] = multiply->operands[0];
    add->operands[1] = multiply->operands[1];
    add->operands[2] = addend;
    add->num_operands = 3;
    anvil_opt_erase_instr(multiply);
    return true;
}

enum { SR_EXTEND_DEPTH = 4 };

/* `value` extended by `ext` to `wide` ahead of `position`: a constant
 * directly, an extension of a single-reader no-wrap operation distributed
 * in turn. */
static anvil_value_t *extend_operand(anvil_ctx_t *ctx, const anvil_def_use_t *uses, anvil_instr_t *position, anvil_op_t ext,
                                     anvil_type_t *wide, anvil_value_t *value, unsigned depth);

/* The no-wrap operation `ext` (an extension) may distribute over.  Not a
 * written-out absolute value, never negative: its extension is a zero
 * extension (value facts), one operation where the distributed one is
 * three. */
static anvil_instr_t *distributable(const anvil_def_use_t *uses, anvil_op_t ext, const anvil_value_t *value)
{
    anvil_instr_t *narrow = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!narrow || !narrow->no_wrap || narrow->num_operands != 2 || !narrow->result || !anvil_type_is_integer(narrow->result->type) ||
        (narrow->op != ANVIL_OP_ADD && narrow->op != ANVIL_OP_SUB && narrow->op != ANVIL_OP_MUL) ||
        narrow->result->type->is_signed != (ext == ANVIL_OP_SEXT) || anvil_opt_sign_mask_magnitude(narrow))
        return NULL;
    return anvil_def_use_count(uses, value) == 1 ? narrow : NULL;
}

/* Rewrites `instr` (ext of a distributable operation) in place into the
 * wide operation over extended operands; the narrow one goes. */
static bool distribute_extension(anvil_ctx_t *ctx, const anvil_def_use_t *uses, anvil_instr_t *instr, unsigned depth)
{
    anvil_instr_t *narrow = instr->operands[0]->data.instr;
    anvil_type_t *wide = instr->result->type;
    anvil_value_t *left = extend_operand(ctx, uses, instr, instr->op, wide, narrow->operands[0], depth + 1);
    anvil_value_t *right = left ? extend_operand(ctx, uses, instr, instr->op, wide, narrow->operands[1], depth + 1) : NULL;
    if (!right || !anvil_instr_reserve_operands(instr, 2))
        return false;
    instr->op = narrow->op;
    instr->no_wrap = true;
    instr->operands[0] = left;
    instr->operands[1] = right;
    instr->num_operands = 2;
    anvil_opt_erase_instr(narrow);
    return true;
}

static anvil_value_t *extend_operand(anvil_ctx_t *ctx, const anvil_def_use_t *uses, anvil_instr_t *position, anvil_op_t ext,
                                     anvil_type_t *wide, anvil_value_t *value, unsigned depth)
{
    if (value->kind == ANVIL_VAL_CONST_INT)
        return anvil_opt_make_const_int(ctx, wide, ext == ANVIL_OP_SEXT ? value->data.i : (int64_t)anvil_const_int_unsigned_value(value));
    anvil_instr_t *extension = anvil_instr_create(ctx, ext, wide, value->name);
    if (!extension || !anvil_instr_add_operand(extension, value))
        return NULL;
    anvil_opt_insert_before(position, extension);
    if (depth < SR_EXTEND_DEPTH && distributable(uses, ext, value) && !distribute_extension(ctx, uses, extension, depth))
        return NULL;
    return extension->result;
}

/* Every extension of a single-reader no-wrap operation to a type that
 * fits the target's word, distributed (a register pair costs more than
 * the extension; known_bits narrows such operations to the word). */
static anvil_pass_result_t distribute_extensions(anvil_func_t *func, anvil_ctx_t *ctx)
{
    bool any = false;
    for (anvil_block_t *block = func->blocks; block && !any; block = block->next)
        for (anvil_instr_t *instr = block->first; instr && !any; instr = instr->next)
            any = instr->no_wrap;
    if (!any)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_def_use_t uses;
    if (!anvil_def_use_build(func, &uses))
        return ANVIL_PASS_RUN_ERROR;
    bool changed = false, ok = true;
    for (anvil_block_t *block = func->blocks; block && ok; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr && ok; instr = instr->next) {
            if ((instr->op != ANVIL_OP_SEXT && instr->op != ANVIL_OP_ZEXT) || instr->num_operands != 1 || !instr->result ||
                !anvil_type_is_integer(instr->result->type) || anvil_opt_wider_than_word(ctx, instr->result->type) ||
                !distributable(&uses, instr->op, instr->operands[0]))
                continue;
            ok = distribute_extension(ctx, &uses, instr, 0);
            changed = true;
        }
    }
    anvil_def_use_destroy(&uses);
    return !ok ? ANVIL_PASS_RUN_ERROR : changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* `value` as an exact truncation (no-wrap TRUNC): its wide source. */
static anvil_value_t *exact_source(const anvil_value_t *value)
{
    const anvil_instr_t *trunc = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    return trunc && trunc->op == ANVIL_OP_TRUNC && trunc->no_wrap && trunc->num_operands == 1 ? trunc->operands[0] : NULL;
}

/* Whether `user` extends a value of type `narrow` back to `wide` by
 * `narrow`'s signedness: of an exact truncation from `wide`, that is the
 * truncation's source. */
static bool extends_back(const anvil_instr_t *user, const anvil_type_t *narrow, const anvil_type_t *wide)
{
    return user->op == (narrow->is_signed ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT) && user->num_operands == 1 && user->result &&
           anvil_types_equal(user->result->type, wide);
}

/* Single-index GEPs give their index's constant parts to the address: an
 * exact truncation the GEP would extend back indexes as its wide source
 * (pointer-wide, or extended alike), and a constant term
 * (anvil_memory_index_term) moves into a base of its own,
 * gep p, x + c -> gep (gep p, c), x, as LICM splits an invariant term.
 * Accesses at constant distances from one index then share that index
 * (t[k] and t[k - 1]): one stream for loop strength reduction, the
 * distance a displacement or a base computed once. */
static anvil_pass_result_t peel_gep_indices(anvil_func_t *func, anvil_ctx_t *ctx)
{
    size_t pointer_size = ctx->data_layout.pointer.size;
    anvil_type_t *offset_type = anvil_address_integer(ctx, true);
    bool changed = false;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *gep = block->first; gep; gep = gep->next) {
            if (gep->op != ANVIL_OP_GEP || gep->num_operands != 2 || !gep->result)
                continue;
            anvil_value_t *index = gep->operands[1];
            anvil_value_t *wide = exact_source(index);
            if (wide && anvil_type_is_integer(wide->type) &&
                (wide->type->size == pointer_size || (wide->type->size < pointer_size && wide->type->is_signed == index->type->is_signed))) {
                gep->operands[1] = wide;
                changed = true;
                index = wide;
            }
            anvil_instr_t *term = index->kind == ANVIL_VAL_INSTR ? index->data.instr : NULL;
            anvil_type_t *element = gep->aux_type;
            anvil_gep_step_t step;
            int64_t amount;
            if (!term || term->num_operands != 2 || term->operands[0]->kind == ANVIL_VAL_CONST_INT ||
                !anvil_gep_analyze_step(&element, index, 0, &step) || step.kind != ANVIL_GEP_STEP_SCALE ||
                !anvil_memory_index_term(term, step.amount, pointer_size, &amount))
                continue;
            anvil_value_t *offset = anvil_opt_make_const_int(ctx, offset_type, amount);
            if (!offset || !anvil_opt_split_gep(ctx, gep, gep, offset, term->operands[0]))
                return ANVIL_PASS_RUN_ERROR;
            changed = true;
        }
    }
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* Where an extension of `value` runs once: right where it is defined (a
 * parameter: at the function's start), outside any loop the value is
 * invariant in.  NULL when there is no such place. */
static anvil_instr_t *extension_position(const anvil_func_t *func, const anvil_value_t *value)
{
    anvil_instr_t *position = NULL;
    if (value->kind == ANVIL_VAL_PARAM)
        position = func->blocks ? func->blocks->first : NULL;
    else if (value->kind == ANVIL_VAL_INSTR && value->data.instr->parent)
        position = value->data.instr->next;
    while (position && position->op == ANVIL_OP_PHI)
        position = position->next;
    return position;
}

/* `value` extended to `wide` (sign or zero) at its extension_position,
 * which exists; NULL only on allocation failure. */
static anvil_value_t *extended_once(anvil_func_t *func, anvil_ctx_t *ctx, anvil_value_t *value, anvil_type_t *wide, bool sign)
{
    anvil_instr_t *position = extension_position(func, value);
    anvil_instr_t *extension = anvil_instr_create(ctx, sign ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT, wide, value->name);
    if (!extension || !anvil_instr_add_operand(extension, value))
        return NULL;
    anvil_opt_insert_before(position, extension);
    return extension->result;
}

/* Whether a remainder fits `narrow` (a truncation of it is exact): a
 * signed one by a constant c with |c| <= 2^(bits-1) into a signed type, an
 * unsigned one by c <= 2^(bits-1) (or 2^bits into an unsigned type). */
static bool remainder_fits(const anvil_value_t *value, const anvil_type_t *narrow)
{
    const anvil_instr_t *rem = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!rem || (rem->op != ANVIL_OP_SMOD && rem->op != ANVIL_OP_UMOD) || rem->num_operands != 2 || rem->operands[1]->kind != ANVIL_VAL_CONST_INT)
        return false;
    unsigned bits = anvil_type_bit_width(narrow);
    if (!bits || bits >= 64)
        return false;
    int64_t min, max;
    anvil_opt_int_limits(bits, !narrow->is_signed, &min, &max);
    uint64_t limit = (uint64_t)max + 1;
    if (rem->op == ANVIL_OP_UMOD)
        return anvil_const_int_unsigned_value(rem->operands[1]) <= limit;
    return narrow->is_signed && anvil_opt_magnitude(rem->operands[1]->data.i) <= limit;
}

/* Truncations of remainders that fit the narrow type are exact. */
static bool mark_exact_truncations(anvil_func_t *func)
{
    bool changed = false;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            if (instr->op == ANVIL_OP_TRUNC && !instr->no_wrap && instr->num_operands == 1 && instr->result &&
                remainder_fits(instr->operands[0], instr->result->type)) {
                instr->no_wrap = true;
                changed = true;
            }
    return changed;
}

/* A narrow PHI read only by extensions to one wide type (by the narrow
 * type's signedness), each incoming value a constant or an exact
 * truncation from that type, is a PHI of the wide type: a loop-carried
 * value then stays wide, with no extension and truncation per iteration.
 * Only where the wide type fits the target's word (a pair of words costs
 * more than the extension). */
static anvil_pass_result_t widen_exact_phis(anvil_func_t *func, anvil_ctx_t *ctx)
{
    bool changed = false;
    unsigned word = anvil_opt_word_bits(ctx);
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *phi = block->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
            anvil_type_t *narrow = phi->result ? phi->result->type : NULL, *wide = NULL;
            if (!narrow || !anvil_type_is_integer(narrow) || narrow->kind == ANVIL_TYPE_I1)
                continue;
            bool exact = false, ok = phi->num_phi_incoming > 0;
            for (size_t k = 0; ok && k < phi->num_phi_incoming; k++) {
                anvil_value_t *source = exact_source(phi->operands[k]);
                if (source) {
                    ok = !wide || anvil_types_equal(wide, source->type);
                    wide = source->type;
                    exact = true;
                } else {
                    ok = phi->operands[k]->kind == ANVIL_VAL_CONST_INT;
                }
            }
            size_t readers = 0;
            for (anvil_block_t *b = func->blocks; ok && exact && b; b = b->next)
                for (anvil_instr_t *user = b->first; ok && user; user = user->next)
                    for (size_t o = 0; ok && o < user->num_operands; o++)
                        if (user->operands[o] == phi->result) {
                            ok = extends_back(user, narrow, wide);
                            readers++;
                        }
            if (!ok || !exact || !readers || anvil_type_bit_width(wide) > word)
                continue;
            anvil_instr_t *widened = anvil_opt_make_phi(ctx, wide, phi->num_phi_incoming, phi->result->name);
            anvil_value_t **values = widened ? anvil_ctx_calloc(ctx, phi->num_phi_incoming, sizeof(*values)) : NULL;
            for (size_t k = 0; values && k < phi->num_phi_incoming; k++) {
                anvil_value_t *incoming = phi->operands[k];
                values[k] = incoming->kind == ANVIL_VAL_CONST_INT
                                ? anvil_opt_make_const_int(ctx, wide, anvil_const_int_signed_value(incoming))
                                : exact_source(incoming);
                if (!values[k]) {
                    values = NULL;
                    break;
                }
            }
            if (!values)
                return ANVIL_PASS_RUN_ERROR;
            for (size_t k = 0; k < phi->num_phi_incoming; k++)
                anvil_opt_phi_append(widened, values[k], phi->phi_blocks[k]);
            anvil_opt_insert_before(phi, widened);
            for (anvil_block_t *b = func->blocks; b; b = b->next)
                for (anvil_instr_t *user = b->first; user; user = user->next)
                    if (extends_back(user, narrow, wide) && user->operands[0] == phi->result)
                        anvil_opt_replace_uses_in_func(func, user->result, widened->result);
            changed = true;
        }
    }
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* Whether the integer compare `compare` can read the wide values of the
 * exact truncations it compares: one side at least is one, the compare
 * holds for the wide type (an order compares by its type's signedness,
 * which a truncation may change: an order only where the wide type has the
 * narrow one's signedness), the wide values fit the target's word (a
 * register pair compares in more steps than the narrow values; known_bits
 * narrows such compares), and the other side is an exact truncation of the
 * same wide type, a constant, or a value with an extension_position. */
static bool compare_widens(const anvil_func_t *func, const anvil_instr_t *compare)
{
    if (!anvil_op_is_compare(compare->op) || compare->num_operands != 2 || !compare->result || !anvil_type_is_integer(compare->operands[0]->type))
        return false;
    const anvil_value_t *left = exact_source(compare->operands[0]), *right = exact_source(compare->operands[1]);
    const anvil_value_t *wide = left ? left : right;
    if (!wide || !anvil_sem_cmp_types(compare->op, wide->type, wide->type, compare->result->type) || anvil_opt_wider_than_word(func->parent->ctx, wide->type))
        return false;
    if (anvil_op_is_order_compare(compare->op) && wide->type->is_signed != compare->operands[0]->type->is_signed)
        return false;
    if (left && right)
        return anvil_types_equal(left->type, right->type);
    const anvil_value_t *other = compare->operands[left ? 1 : 0];
    return other->kind == ANVIL_VAL_CONST_INT || extension_position(func, other);
}

/* `compare`, planned by plan_widened_compares, reads the wide values: the
 * exact truncations' sources, a constant or the other value extended by
 * the narrow type's signedness.  False only on allocation failure. */
static bool widen_compare(anvil_func_t *func, anvil_ctx_t *ctx, anvil_instr_t *compare)
{
    anvil_value_t *sides[2] = {exact_source(compare->operands[0]), exact_source(compare->operands[1])};
    anvil_value_t *wide = sides[0] ? sides[0] : sides[1];
    for (size_t side = 0; side < 2; side++) {
        anvil_value_t *operand = compare->operands[side];
        if (!sides[side] && operand->kind == ANVIL_VAL_CONST_INT)
            sides[side] = anvil_opt_make_const_int(ctx, wide->type, anvil_const_int_signed_value(operand));
        else if (!sides[side])
            sides[side] = extended_once(func, ctx, operand, wide->type, operand->type->is_signed);
        if (!sides[side])
            return false;
    }
    compare->operands[0] = sides[0];
    compare->operands[1] = sides[1];
    return true;
}

/* Whether every reader of the exact truncation `narrow` of `wide` is a
 * compare planned to widen (`widens`, by def-use index) or an extension of
 * it back to `wide`'s type by its signedness: folding then lets the
 * truncation die, where folding some readers would keep both values live
 * (a register copy each, as after a widened loop whose counter's narrow
 * view goes on into an outer one). */
static bool folds_entirely(const anvil_def_use_t *uses, const bool *widens, const anvil_value_t *narrow, const anvil_value_t *wide)
{
    size_t definition = anvil_def_use_definition(uses, narrow);
    if (definition == SIZE_MAX)
        return false;
    for (size_t use = uses->use_offsets[definition]; use < uses->use_offsets[definition + 1]; use++) {
        if (!widens[uses->users[use]] && !extends_back(uses->instructions[uses->users[use]], narrow->type, wide->type))
            return false;
    }
    return true;
}

/* Which compares widen (`widens`, by def-use index): those compare_widens
 * accepts whose exact truncations then die, a compare dropped when one of
 * its truncations is read by something that stays narrow, until no
 * compare drops. */
static void plan_widened_compares(const anvil_func_t *func, const anvil_def_use_t *uses, bool *widens)
{
    for (size_t index = 0; index < uses->count; index++)
        widens[index] = compare_widens(func, uses->instructions[index]);
    for (bool dropped = true; dropped;) {
        dropped = false;
        for (size_t index = 0; index < uses->count; index++) {
            const anvil_instr_t *compare = uses->instructions[index];
            for (size_t side = 0; side < 2 && widens[index]; side++) {
                const anvil_value_t *wide = exact_source(compare->operands[side]);
                if (wide && !folds_entirely(uses, widens, compare->operands[side], wide)) {
                    widens[index] = false;
                    dropped = true;
                }
            }
        }
    }
}

/* Exact truncations fold away where the wide value serves.  A compare of
 * two, or of one and another value (a constant, or a value extended once
 * where it is defined), compares the wide values, the narrow values being
 * their extensions by the narrow type's signedness, where the compare
 * holds for the wide type and the truncations then die
 * (plan_widened_compares).  An extension of one back to the wide type by
 * that signedness is the wide value.  The plan allocates nothing; a
 * failed allocation while folding is an error, the folds made before it
 * kept. */
static anvil_pass_result_t fold_exact_truncations(anvil_func_t *func, anvil_ctx_t *ctx)
{
    bool exact = false;
    for (anvil_block_t *block = func->blocks; block && !exact; block = block->next)
        for (anvil_instr_t *instr = block->first; instr && !exact; instr = instr->next)
            exact = instr->op == ANVIL_OP_TRUNC && instr->no_wrap;
    anvil_def_use_t uses = {0};
    bool *widens = NULL;
    if (exact) {
        if (!anvil_def_use_build(func, &uses))
            return ANVIL_PASS_RUN_ERROR;
        widens = anvil_ctx_calloc(ctx, uses.count ? uses.count : 1, sizeof(*widens));
        if (!widens) {
            anvil_def_use_destroy(&uses);
            return ANVIL_PASS_RUN_ERROR;
        }
        plan_widened_compares(func, &uses, widens);
    }
    /* The compares first, as planned: folding the extensions back changes
     * operands the plan saw. */
    bool changed = false, failed = false;
    for (anvil_block_t *block = func->blocks; block && widens && !failed; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr && !failed; instr = instr->next) {
            size_t index = instr->result ? anvil_def_use_definition(&uses, instr->result) : SIZE_MAX;
            if (index != SIZE_MAX && widens[index]) {
                failed = !widen_compare(func, ctx, instr);
                changed = true;
            }
        }
    }
    for (anvil_block_t *block = func->blocks; block && !failed; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            anvil_value_t *wide = instr->num_operands == 1 ? exact_source(instr->operands[0]) : NULL;
            if (wide && extends_back(instr, instr->operands[0]->type, wide->type) && anvil_opt_replace_uses_in_func(func, instr->result, wide) > 0)
                changed = true;
        }
    }
    free(widens);
    if (exact)
        anvil_def_use_destroy(&uses);
    return failed ? ANVIL_PASS_RUN_ERROR : changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* A compare of extensions of one narrow type (or of one and a constant it
 * represents) compares the narrow values: ext(a) == ext(b) is a == b,
 * sext(c) != 0 is c != 0, sext(a) < sext(b) is a < b (zext and unsigned
 * orders alike).  The extensions often go then, and the narrow values'
 * loads with them (a C char promoted to int only to be compared).  Exact
 * truncations are left to fold_exact_truncations, which widens them. */
static bool narrow_extended_compare(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    if (!anvil_op_is_compare(instr->op) || instr->num_operands != 2)
        return false;
    bool equality = !anvil_op_is_order_compare(instr->op);
    bool unsigned_order = anvil_op_is_unsigned_compare(instr->op);
    anvil_op_t kind = ANVIL_OP_NOP;
    anvil_type_t *narrow = NULL;
    anvil_value_t *sides[2] = {NULL, NULL};
    for (size_t side = 0; side < 2; side++) {
        anvil_value_t *operand = instr->operands[side];
        if (operand->kind != ANVIL_VAL_INSTR || !operand->data.instr)
            continue;
        const anvil_instr_t *ext = operand->data.instr;
        if ((ext->op != ANVIL_OP_SEXT && ext->op != ANVIL_OP_ZEXT) || ext->num_operands != 1)
            continue;
        anvil_value_t *source = ext->operands[0];
        if (!anvil_type_is_integer(source->type) || source->type->kind == ANVIL_TYPE_I1 || exact_source(source))
            return false;
        if ((kind != ANVIL_OP_NOP && kind != ext->op) || (narrow && !anvil_types_equal(narrow, source->type)))
            return false;
        kind = ext->op;
        narrow = source->type;
        sides[side] = source;
    }
    if (!narrow)
        return false;
    /* The narrow order (anvil_narrow_compare_order: a signed order of
     * zero-extended values is the unsigned order of the narrow ones), on
     * narrow values whose own type orders them so. */
    unsigned bits = anvil_type_bit_width(narrow), compare_bits = anvil_type_bit_width(instr->operands[0]->type);
    bool narrow_unsigned;
    if (!anvil_narrow_compare_order(bits, kind, equality, unsigned_order, compare_bits, &narrow_unsigned) || (!equality && narrow->is_signed == narrow_unsigned))
        return false;
    anvil_op_t op = instr->op;
    if (!equality && narrow_unsigned && !unsigned_order)
        op = anvil_op_unsigned_order(op);
    for (size_t side = 0; side < 2; side++) {
        if (sides[side])
            continue;
        anvil_value_t *operand = instr->operands[side];
        int64_t value;
        if (operand->kind != ANVIL_VAL_CONST_INT ||
            !anvil_narrow_compare_constant(bits, kind, equality, unsigned_order, compare_bits, operand->data.i, &value, &narrow_unsigned) ||
            !(sides[side] = anvil_opt_make_const_int(ctx, narrow, anvil_opt_extend((uint64_t)value, bits, narrow->is_signed))))
            return false;
    }
    instr->op = op;
    instr->operands[0] = sides[0];
    instr->operands[1] = sides[1];
    return true;
}

/* Strength reduction pass */
/* One side of a range test on x: x >= lo (lower) or x <= hi, from x op c
 * or c op x with a constant c, in the signedness of the compare. */
typedef struct {
    anvil_value_t *x;
    int64_t bound;
    bool lower, is_unsigned;
} range_side_t;

/* An integer constant as a value of `bits` bits, signed or not. */
static int64_t range_constant(const anvil_value_t *constant, unsigned bits, bool is_unsigned)
{
    return is_unsigned ? (int64_t)(constant->data.u & anvil_opt_width_mask(bits)) : anvil_opt_sign_extend(constant->data.u, bits);
}

/* A bound in an order that compares unsigned and signed values alike. */
static int64_t range_key(int64_t value, bool is_unsigned)
{
    return is_unsigned ? (int64_t)((uint64_t)value ^ (UINT64_C(1) << 63)) : value;
}

static bool range_side(const anvil_value_t *value, range_side_t *side)
{
    if (value->kind != ANVIL_VAL_INSTR || !value->data.instr || value->data.instr->num_operands != 2)
        return false;
    const anvil_instr_t *cmp = value->data.instr;
    anvil_op_t op = cmp->op;
    anvil_value_t *a = cmp->operands[0], *b = cmp->operands[1];
    bool constant_left = a->kind == ANVIL_VAL_CONST_INT && b->kind != ANVIL_VAL_CONST_INT;
    if (constant_left) {
        /* c op x is x op' c. */
        if (!anvil_op_is_order_compare(op))
            return false;
        op = anvil_op_swapped_compare(op);
        anvil_value_t *t = a;
        a = b;
        b = t;
    }
    if (b->kind != ANVIL_VAL_CONST_INT || a->kind == ANVIL_VAL_CONST_INT || !anvil_type_is_integer(a->type) || a->type->kind == ANVIL_TYPE_I1)
        return false;
    unsigned bits = anvil_type_bit_width(a->type);
    if (bits == 0 || bits > 64)
        return false;
    side->x = a;
    side->is_unsigned = anvil_op_is_unsigned_compare(op);
    if (side->is_unsigned == a->type->is_signed)
        return false;
    /* The constant as a value of x's width and signedness. */
    int64_t c = range_constant(b, bits, side->is_unsigned);
    int64_t min, max;
    anvil_opt_int_limits(bits, side->is_unsigned, &min, &max);
    switch (op) {
    case ANVIL_OP_CMP_GE: case ANVIL_OP_CMP_UGE: side->lower = true; side->bound = c; return true;
    case ANVIL_OP_CMP_LE: case ANVIL_OP_CMP_ULE: side->lower = false; side->bound = c; return true;
    case ANVIL_OP_CMP_GT:
        side->lower = true; side->bound = (int64_t)((uint64_t)c + 1); return c < max;
    case ANVIL_OP_CMP_LT:
        side->lower = false; side->bound = (int64_t)((uint64_t)c - 1); return c > min;
    case ANVIL_OP_CMP_UGT:
        side->lower = true; side->bound = (int64_t)((uint64_t)c + 1); return (uint64_t)c < (uint64_t)max;
    case ANVIL_OP_CMP_ULT:
        side->lower = false; side->bound = (int64_t)((uint64_t)c - 1); return c != 0;
    default:
        return false;
    }
}

/* The values a range side holds for, [*low, *high] as order keys
 * (range_key), or, with `negate`, those it fails for.  False when that set
 * is empty. */
static bool range_interval(const range_side_t *side, bool negate, int64_t *low, int64_t *high)
{
    int64_t min, max;
    anvil_opt_int_limits(anvil_type_bit_width(side->x->type), side->is_unsigned, &min, &max);
    bool lower = side->lower != negate;
    int64_t bound = side->bound;
    if (negate) {
        if (range_key(bound, side->is_unsigned) == range_key(side->lower ? min : max, side->is_unsigned))
            return false;
        bound = side->lower ? (int64_t)((uint64_t)bound - 1) : (int64_t)((uint64_t)bound + 1);
    }
    *low = range_key(lower ? bound : min, side->is_unsigned);
    *high = range_key(lower ? max : bound, side->is_unsigned);
    return true;
}

/* A select on x nested in another on x, as a clamp
 * (v < lo ? lo : v > hi ? hi : v):
 *     inner = select(c_in(x), B, x)    (or select(c_in(x), x, B))
 *     outer = select(c_out(x), P, Q)   (inner one of P, Q)
 * Where inner is not x it is B, and if c_out takes one value over all
 * those x and at B, c_out(inner) is c_out(x): the outer test reads inner,
 * so x's last reader can be the inner select and the clamp needs no copy
 * of x.  The outer test must have no other reader (it is replaced). */
static anvil_pass_result_t chain_clamp(anvil_ctx_t *ctx, anvil_func_t *func, anvil_instr_t *outer)
{
    if (outer->op != ANVIL_OP_SELECT || outer->num_operands != 3 || outer->operands[0]->kind != ANVIL_VAL_INSTR)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_instr_t *test = outer->operands[0]->data.instr;
    range_side_t out_side;
    if (!range_side(outer->operands[0], &out_side))
        return ANVIL_PASS_RUN_UNCHANGED;
    for (size_t arm = 1; arm < 3; arm++) {
        const anvil_value_t *candidate = outer->operands[arm];
        const anvil_instr_t *inner = candidate->kind == ANVIL_VAL_INSTR ? candidate->data.instr : NULL;
        if (!inner || inner->op != ANVIL_OP_SELECT || inner->num_operands != 3)
            continue;
        range_side_t in_side;
        bool keeps_on_true = inner->operands[1] == out_side.x;
        const anvil_value_t *replacement = inner->operands[keeps_on_true ? 2 : 1];
        if (inner->operands[keeps_on_true ? 1 : 2] != out_side.x || replacement->kind != ANVIL_VAL_CONST_INT ||
            !range_side(inner->operands[0], &in_side) || in_side.x != out_side.x)
            continue;
        int64_t replaced_low, replaced_high, true_low, true_high;
        if (!range_interval(&in_side, keeps_on_true, &replaced_low, &replaced_high) || !range_interval(&out_side, false, &true_low, &true_high))
            continue;
        int64_t constant = range_key(range_constant(replacement, anvil_type_bit_width(out_side.x->type), out_side.is_unsigned), out_side.is_unsigned);
        bool inside = true_low <= replaced_low && replaced_high <= true_high;
        bool apart = replaced_high < true_low || true_high < replaced_low;
        bool constant_inside = true_low <= constant && constant <= true_high;
        if ((!(inside && constant_inside) && !(apart && !constant_inside)) || anvil_opt_count_readers(func, test->result, 2) != 1)
            continue;
        anvil_value_t *x = out_side.x;
        anvil_instr_t *moved = anvil_opt_make_instr(ctx, test->op, test->result->type, test->operands[0] == x ? inner->result : test->operands[0],
                                                    test->operands[1] == x ? inner->result : test->operands[1], test->result->name);
        if (!moved)
            return ANVIL_PASS_RUN_ERROR;
        anvil_opt_insert_before(outer, moved);
        outer->operands[0] = moved->result;
        return ANVIL_PASS_RUN_CHANGED;
    }
    return ANVIL_PASS_RUN_UNCHANGED;
}

/* Two tests of one x against constants that bound it from both ends:
 * lo <= x && x <= hi with lo <= hi, or (`either`) x <= h || x >= l with
 * h + 1 < l, which fails exactly on [h + 1, l - 1].  *side is a side of
 * the pair (its x and signedness); *low and *high are the range. */
static bool range_pair(const anvil_value_t *first, const anvil_value_t *second, bool either, range_side_t *side, int64_t *low, int64_t *high)
{
    range_side_t a, b;
    if (!range_side(first, &a) || !range_side(second, &b) || a.x != b.x || a.lower == b.lower || a.is_unsigned != b.is_unsigned)
        return false;
    const range_side_t *from = a.lower ? &a : &b, *to = a.lower ? &b : &a;
    bool is_unsigned = from->is_unsigned;
    int64_t from_key = range_key(from->bound, is_unsigned), to_key = range_key(to->bound, is_unsigned);
    *side = *from;
    if (!either) {
        *low = from->bound;
        *high = to->bound;
        return from_key <= to_key;
    }
    if (to_key >= from_key || to_key + 1 == from_key)
        return false;
    *low = (int64_t)((uint64_t)to->bound + 1);
    *high = (int64_t)((uint64_t)from->bound - 1);
    return true;
}

/* Whether a range check of x computes its offset in an extension of x
 * (load_extension): x is a narrow load, which every target loads extended by its signedness (the
 * extension then costs nothing); the check orders it by that signedness
 * (range_side), which the extension keeps.  The offset then needs no wrap
 * to x's width, which a target computing in words masks. */
static bool range_widens(anvil_ctx_t *ctx, const anvil_value_t *x)
{
    const anvil_instr_t *load = x->kind == ANVIL_VAL_INSTR ? x->data.instr : NULL;
    return load && load->op == ANVIL_OP_LOAD && anvil_type_is_integer(x->type) && x->type->kind != ANVIL_TYPE_I1 &&
           anvil_type_bit_width(x->type) < anvil_opt_word_bits(ctx);
}

/* The extension `op` of narrow load `x` that its range checks read, right
 * after the load: one already there, to any width up to the word's (the
 * offset of a value of x's width needs no wrap in any wider one), or
 * *made to the word, `word` (NULL on allocation failure), to insert
 * there.  The checks of one load then read one value, so two of them
 * merge (merge_range_checks), and one the code reads anyway costs no
 * copy. */
static anvil_value_t *load_extension(anvil_ctx_t *ctx, anvil_value_t *x, anvil_op_t op, anvil_type_t *word, anvil_instr_t **made)
{
    *made = NULL;
    for (anvil_instr_t *next = x->data.instr->next; next && (next->op == ANVIL_OP_ZEXT || next->op == ANVIL_OP_SEXT); next = next->next)
        if (next->op == op && next->operands[0] == x && next->result && anvil_type_bit_width(next->result->type) <= anvil_type_bit_width(word))
            return next->result;
    *made = anvil_opt_make_instr(ctx, op, word, x, NULL, "range");
    return *made ? (*made)->result : NULL;
}

/* lo <= x && x <= hi (an `and` of the two tests, or select(t1, t2, false))
 * with constants lo <= hi is one unsigned compare, (x - lo) u<= hi - lo:
 * values below lo wrap above hi - lo (in x's extension where range_widens).  x < lo || x > hi (an `or`) is the
 * opposite one, (x - lo) u> hi - lo.  C's `t1 && t2` as a value reaches
 * here as zext(t1 & t2) (anvil_opt_fold_select).  Returns an error only
 * on allocation failure. */
static anvil_pass_result_t reduce_range_check(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    if (!instr->result)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_value_t *first = NULL, *second = NULL;
    bool either = false;
    if (instr->result->type->kind != ANVIL_TYPE_I1) {
        return ANVIL_PASS_RUN_UNCHANGED;
    } else if ((instr->op == ANVIL_OP_AND || instr->op == ANVIL_OP_OR) && instr->num_operands == 2) {
        first = instr->operands[0];
        second = instr->operands[1];
        either = instr->op == ANVIL_OP_OR;
    } else if (instr->op == ANVIL_OP_SELECT && instr->num_operands == 3 && instr->operands[2]->kind == ANVIL_VAL_CONST_INT &&
               instr->operands[2]->data.i == 0) {
        first = instr->operands[0];
        second = instr->operands[1];
    } else {
        return ANVIL_PASS_RUN_UNCHANGED;
    }
    range_side_t side;
    int64_t low, high;
    if (!range_pair(first, second, either, &side, &low, &high))
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_instr_t *extended = NULL;
    anvil_value_t *x = side.x;
    if (range_widens(ctx, side.x)) {
        anvil_type_t *word = anvil_type_int_of_width(ctx, anvil_opt_word_bits(ctx), !side.is_unsigned);
        x = word ? load_extension(ctx, side.x, side.is_unsigned ? ANVIL_OP_ZEXT : ANVIL_OP_SEXT, word, &extended) : NULL;
        if (!x)
            return word ? ANVIL_PASS_RUN_ERROR : ANVIL_PASS_RUN_UNCHANGED;
    }
    anvil_type_t *type = x->type;
    anvil_type_t *unsigned_type = anvil_type_int_of_width(ctx, anvil_type_bit_width(type), false);
    if (!unsigned_type)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_value_t *lo = anvil_opt_make_const_int(ctx, type, low);
    anvil_value_t *span = anvil_opt_make_const_int(ctx, unsigned_type, (int64_t)((uint64_t)high - (uint64_t)low));
    anvil_instr_t *offset = lo && span && x ? anvil_opt_make_binary(ctx, ANVIL_OP_SUB, type, x, lo, "division.reduce") : NULL;
    bool cast = offset && !anvil_types_equal(type, unsigned_type);
    anvil_instr_t *distance = cast ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, unsigned_type, offset->result, NULL, "range") : NULL;
    anvil_value_t *checked = distance ? distance->result : offset ? offset->result : NULL;
    if (!checked || (cast && !distance))
        return ANVIL_PASS_RUN_ERROR;
    if (extended)
        anvil_opt_insert_before(side.x->data.instr->next, extended);
    anvil_opt_insert_before(instr, offset);
    if (distance)
        anvil_opt_insert_before(instr, distance);
    instr->op = either ? ANVIL_OP_CMP_UGT : ANVIL_OP_CMP_ULE;
    instr->operands[0] = checked;
    instr->operands[1] = span;
    instr->num_operands = 2;
    instr->no_wrap = false;
    return ANVIL_PASS_RUN_CHANGED;
}

/* `value` as a reduced range check (x - lo) u<= span (reduce_range_check's
 * form, through the bitcast to unsigned, or x u<= span itself): x, lo and
 * span in x's width. */
static bool reduced_range(const anvil_value_t *value, anvil_value_t **x, uint64_t *low, uint64_t *span)
{
    const anvil_instr_t *test = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!test || test->num_operands != 2 || (test->op != ANVIL_OP_CMP_ULE && test->op != ANVIL_OP_CMP_ULT) ||
        test->operands[1]->kind != ANVIL_VAL_CONST_INT)
        return false;
    anvil_value_t *distance = test->operands[0];
    unsigned bits = anvil_type_is_integer(distance->type) ? anvil_type_bit_width(distance->type) : 0;
    if (!bits || distance->type->kind == ANVIL_TYPE_I1)
        return false;
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t bound = test->operands[1]->data.u & mask;
    if (test->op == ANVIL_OP_CMP_ULT && bound == 0)
        return false;
    *span = test->op == ANVIL_OP_CMP_ULT ? bound - 1 : bound;
    const anvil_instr_t *def = distance->kind == ANVIL_VAL_INSTR ? distance->data.instr : NULL;
    if (def && def->op == ANVIL_OP_BITCAST && def->num_operands == 1 && def->operands[0]->kind == ANVIL_VAL_INSTR &&
        anvil_type_is_integer(def->operands[0]->type) && anvil_type_bit_width(def->operands[0]->type) == bits)
        def = def->operands[0]->data.instr;
    if (def && def->op == ANVIL_OP_SUB && def->num_operands == 2 && def->operands[1]->kind == ANVIL_VAL_CONST_INT) {
        *x = def->operands[0];
        *low = def->operands[1]->data.u & mask;
        return true;
    }
    *x = distance;
    *low = 0;
    return true;
}

/* x + c == k is x == k - c, and x - c == k is x == k + c (== and != alike:
 * adding a constant modulo 2^n is a bijection), where the compare is the
 * sum's only reader: the sum then goes, and a target whose arithmetic sets
 * the flags loses no test it had for free. */
static anvil_pass_result_t fold_offset_equalities(anvil_func_t *func, anvil_ctx_t *ctx)
{
    anvil_def_use_t uses;
    if (!anvil_def_use_build(func, &uses))
        return ANVIL_PASS_RUN_ERROR;
    bool changed = false, ok = true;
    for (anvil_block_t *block = func->blocks; block && ok; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if ((instr->op != ANVIL_OP_CMP_EQ && instr->op != ANVIL_OP_CMP_NE) || instr->num_operands != 2)
                continue;
            int side = instr->operands[1]->kind == ANVIL_VAL_CONST_INT ? 0 : 1;
            anvil_value_t *sum = instr->operands[side], *bound = instr->operands[1 - side];
            const anvil_instr_t *offset = sum->kind == ANVIL_VAL_INSTR ? sum->data.instr : NULL;
            if (bound->kind != ANVIL_VAL_CONST_INT || !offset || (offset->op != ANVIL_OP_ADD && offset->op != ANVIL_OP_SUB) || offset->num_operands != 2 ||
                !anvil_type_is_integer(sum->type) || sum->type->kind == ANVIL_TYPE_I1 || anvil_def_use_count(&uses, sum) != 1)
                continue;
            int constant = offset->operands[1]->kind == ANVIL_VAL_CONST_INT ? 1 : offset->op == ANVIL_OP_ADD && offset->operands[0]->kind == ANVIL_VAL_CONST_INT ? 0 : -1;
            if (constant < 0)
                continue;
            uint64_t c = anvil_const_int_unsigned_value(offset->operands[constant]), k = anvil_const_int_unsigned_value(bound);
            anvil_value_t *moved = anvil_opt_make_const_int(ctx, sum->type, (int64_t)(offset->op == ANVIL_OP_ADD ? k - c : k + c));
            if (!(ok = moved != NULL))
                break;
            instr->operands[side] = offset->operands[1 - constant];
            instr->operands[1 - side] = moved;
            changed = true;
        }
    }
    anvil_def_use_destroy(&uses);
    if (!ok)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* Two range checks of x over ranges of one size whose starts differ in one
 * bit k, each range keeping bit k as its start has it ('a' to 'z' and 'A'
 * to 'Z', k = 32): x lies in either exactly when x without bit k lies in
 * the lower one.  *x, *lower (the lower start), *bit and *span describe it. */
static bool ranges_one_bit_apart(const anvil_value_t *first, const anvil_value_t *second, anvil_value_t **x, uint64_t *lower, uint64_t *bit,
                                 uint64_t *span)
{
    anvil_value_t *checked[2];
    uint64_t low[2], size[2];
    if (!reduced_range(first, &checked[0], &low[0], &size[0]) || !reduced_range(second, &checked[1], &low[1], &size[1]) ||
        checked[0] != checked[1] || size[0] != size[1] || low[0] == low[1])
        return false;
    uint64_t mask = anvil_opt_width_mask(anvil_type_bit_width(checked[0]->type));
    *bit = low[0] ^ low[1];
    *lower = low[0] < low[1] ? low[0] : low[1];
    *x = checked[0];
    *span = size[0];
    /* Every value of the lower range has bit k clear (it lies below k in
     * its block of 2k), so the upper range is the lower one plus k. */
    return !(*bit & (*bit - 1)) && !(*lower & *bit) && (*lower & (2 * *bit - 1)) + *span < *bit && *span <= mask - *lower;
}

/* The OR of two range checks one bit apart (ranges_one_bit_apart) is
 * ((x & ~k) - lo) u<= span.  Returns an error only on allocation
 * failure. */
static anvil_pass_result_t merge_range_checks(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    if (instr->op != ANVIL_OP_OR || instr->num_operands != 2 || !instr->result || instr->result->type->kind != ANVIL_TYPE_I1)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_value_t *x;
    uint64_t lower, bit, span;
    if (!ranges_one_bit_apart(instr->operands[0], instr->operands[1], &x, &lower, &bit, &span))
        return ANVIL_PASS_RUN_UNCHANGED;
    unsigned bits = anvil_type_bit_width(x->type);
    anvil_type_t *type = x->type, *unsigned_type = anvil_type_int_of_width(ctx, bits, false);
    anvil_value_t *clear = anvil_opt_make_const_int(ctx, type, (int64_t)(~bit & anvil_opt_width_mask(bits)));
    anvil_value_t *start = anvil_opt_make_const_int(ctx, type, (int64_t)lower);
    anvil_value_t *size = unsigned_type ? anvil_opt_make_const_int(ctx, unsigned_type, (int64_t)span) : NULL;
    anvil_instr_t *folded = clear && start && size ? anvil_opt_make_binary(ctx, ANVIL_OP_AND, type, x, clear, "range.fold") : NULL;
    anvil_instr_t *offset = folded ? anvil_opt_make_binary(ctx, ANVIL_OP_SUB, type, folded->result, start, "range.offset") : NULL;
    bool cast = offset && !anvil_types_equal(type, unsigned_type);
    anvil_instr_t *distance = cast ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, unsigned_type, offset->result, NULL, "range") : NULL;
    if (!offset || (cast && !distance))
        return ANVIL_PASS_RUN_ERROR;
    anvil_opt_insert_before(instr, folded);
    anvil_opt_insert_before(instr, offset);
    if (distance)
        anvil_opt_insert_before(instr, distance);
    instr->op = ANVIL_OP_CMP_ULE;
    instr->operands[0] = distance ? distance->result : offset->result;
    instr->operands[1] = size;
    instr->no_wrap = false;
    return ANVIL_PASS_RUN_CHANGED;
}

bool anvil_opt_tests_combine(const anvil_value_t *first, const anvil_value_t *second, bool either)
{
    range_side_t side;
    int64_t low, high;
    anvil_value_t *x;
    uint64_t lower, bit, span;
    return range_pair(first, second, either, &side, &low, &high) || (either && ranges_one_bit_apart(first, second, &x, &lower, &bit, &span));
}

anvil_pass_result_t anvil_pass_strength_reduce(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    anvil_pass_result_t distributed = distribute_extensions(func, ctx);
    if (distributed == ANVIL_PASS_RUN_ERROR)
        return distributed;
    bool changed = distributed == ANVIL_PASS_RUN_CHANGED;
    changed |= mark_exact_truncations(func);
    anvil_pass_result_t widened = widen_exact_phis(func, ctx);
    if (widened == ANVIL_PASS_RUN_ERROR)
        return widened;
    changed |= widened == ANVIL_PASS_RUN_CHANGED;
    anvil_pass_result_t folded = fold_exact_truncations(func, ctx);
    if (folded == ANVIL_PASS_RUN_ERROR)
        return folded;
    changed |= folded == ANVIL_PASS_RUN_CHANGED;
    anvil_pass_result_t peeled = peel_gep_indices(func, ctx);
    if (peeled == ANVIL_PASS_RUN_ERROR)
        return peeled;
    changed |= peeled == ANVIL_PASS_RUN_CHANGED;
    anvil_pass_result_t moved = fold_offset_equalities(func, ctx);
    if (moved == ANVIL_PASS_RUN_ERROR)
        return moved;
    changed |= moved == ANVIL_PASS_RUN_CHANGED;
    anvil_pass_result_t combined = combine_loads(func, ctx);
    if (combined == ANVIL_PASS_RUN_ERROR)
        return combined;
    changed |= combined == ANVIL_PASS_RUN_CHANGED;
    division_remainders_t remainders;
    if (!collect_remainders(ctx, func, &remainders))
        return ANVIL_PASS_RUN_ERROR;
    
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op == ANVIL_OP_NOP) continue;
            if (instr->op == ANVIL_OP_TRUNC && reduce_byte_swap(ctx, instr)) {
                changed = true;
                continue;
            }
            if (instr->num_operands < 2) continue;
            
            anvil_value_t *lhs = instr->operands[0];
            anvil_value_t *rhs = instr->operands[1];
            int shift;
            if (instr->op == ANVIL_OP_SELECT) {
                anvil_pass_result_t chained = chain_clamp(ctx, func, instr);
                if (chained == ANVIL_PASS_RUN_ERROR) {
                    free(remainders.entries);
                    return chained;
                }
                changed |= chained == ANVIL_PASS_RUN_CHANGED;
            }
            anvil_pass_result_t range = instr->op == ANVIL_OP_AND || instr->op == ANVIL_OP_OR || instr->op == ANVIL_OP_SELECT
                                            ? reduce_range_check(ctx, instr)
                                            : ANVIL_PASS_RUN_UNCHANGED;
            if (range == ANVIL_PASS_RUN_UNCHANGED)
                range = merge_range_checks(ctx, instr);
            if (range == ANVIL_PASS_RUN_ERROR)
                return range;
            if (range == ANVIL_PASS_RUN_CHANGED) {
                changed = true;
                continue;
            }
            if (narrow_extended_compare(ctx, instr)) {
                changed = true;
                continue;
            }
            
            switch (instr->op) {
                case ANVIL_OP_MUL:
                    /* x * 2^n -> x << n */
                    if (anvil_opt_power_of_two(rhs, &shift)) {
                        anvil_value_t *amount = make_shift_const(
                            ctx, lhs->type, shift);
                        if (!amount) break;
                        instr->op = ANVIL_OP_SHL;
                        instr->no_wrap = false;
                        instr->operands[1] = amount;
                        changed = true;
                    } else if (anvil_opt_power_of_two(lhs, &shift)) {
                        /* 2^n * x -> x << n */
                        anvil_value_t *amount = make_shift_const(
                            ctx, rhs->type, shift);
                        if (!amount) break;
                        instr->op = ANVIL_OP_SHL;
                        instr->no_wrap = false;
                        instr->operands[0] = rhs;
                        instr->operands[1] = amount;
                        changed = true;
                    }
                    break;
                    
                case ANVIL_OP_UDIV:
                    /* x / 2^n -> x >> n (unsigned) */
                    if (!anvil_opt_power_of_two(rhs, &shift) && reduce_exact_division(ctx, instr)) {
                        changed = true;
                    } else if (anvil_opt_power_of_two(rhs, &shift)) {
                        instr->no_wrap = false;
                        anvil_value_t *amount = make_shift_const(
                            ctx, lhs->type, shift);
                        if (!amount) break;
                        instr->op = ANVIL_OP_SHR;
                        instr->operands[1] = amount;
                        changed = true;
                    } else if (reduce_constant_division(ctx, &remainders, instr)) {
                        instr->no_wrap = false;
                        changed = true;
                    }
                    break;
                    
                case ANVIL_OP_SDIV:
                case ANVIL_OP_SMOD:
                    if (instr->op == ANVIL_OP_SMOD && reuse_quotient(ctx, instr)) {
                        changed = true;
                        break;
                    }
                    if (reduce_exact_division(ctx, instr) || (anvil_opt_power_of_two(rhs, &shift) && reduce_signed_power(ctx, instr, (unsigned)shift)) ||
                        reduce_constant_division(ctx, &remainders, instr)) {
                        instr->no_wrap = false;
                        changed = true;
                    }

                    break;
                    
                case ANVIL_OP_OR:
                    if (reduce_rotate(ctx, instr) || reduce_byte_swap(ctx, instr))
                        changed = true;
                    break;

                case ANVIL_OP_SHR:
                    if (reduce_population(ctx, instr))
                        changed = true;
                    break;

                case ANVIL_OP_UMOD:
                    /* x % 2^n -> x & (2^n - 1) (unsigned) */
                    if (reuse_quotient(ctx, instr)) {
                        changed = true;
                    } else if (anvil_opt_power_of_two(rhs, &shift)) {
                        anvil_value_t *mask = make_mask_const(
                            ctx, lhs->type, shift);
                        if (!mask) break;
                        instr->op = ANVIL_OP_AND;
                        instr->operands[1] = mask;
                        changed = true;
                    } else if (reduce_constant_division(ctx, &remainders, instr)) {
                        changed = true;
                    }
                    break;
                    
                default:
                    break;
            }
        }
    }
    
    free(remainders.entries);

    /* Contractions are independent (each single-use product feeds one
     * sum): find them all on one use snapshot, then rewrite. */
    if (func->fp_contraction && anvil_ctx_get_last_error(ctx) == ANVIL_OK) {
        anvil_def_use_t uses;
        if (!anvil_def_use_build(func, &uses))
            return ANVIL_PASS_RUN_ERROR;
        size_t count = 0, capacity = 0;
        struct { anvil_instr_t *add; int side; } *found = NULL;
        bool ok = true;
        for (anvil_block_t *block = func->blocks; block && ok; block = block->next) {
            for (anvil_instr_t *instr = block->first; instr && ok; instr = instr->next) {
                int side = instr->op == ANVIL_OP_FADD ? contractible_side(ctx, &uses, instr) : -1;
                if (side < 0)
                    continue;
                if (count == capacity) {
                    capacity = capacity ? capacity * 2 : 8;
                    void *grown = anvil_ctx_realloc(ctx, found, capacity * sizeof(*found));
                    if (!(ok = grown != NULL))
                        break;
                    found = grown;
                }
                found[count].add = instr;
                found[count++].side = side;
            }
        }
        anvil_def_use_destroy(&uses);
        for (size_t item = 0; ok && item < count; item++) {
            ok = contract(found[item].add, found[item].side);
            changed |= ok;
        }
        free(found);
        if (!ok)
            return ANVIL_PASS_RUN_ERROR;
    }

    /* After the contractions, which take a product by 2.0 whole. */
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
            changed |= reduce_doubling(ctx, instr);

    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
