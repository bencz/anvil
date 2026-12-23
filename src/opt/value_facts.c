/* Facts of integer values: the bits each SSA value has known zero or one
 * and its unsigned and signed bounds, one lattice whose parts tighten each
 * other, solved over the function in reverse postorder and refined by the
 * branches whose edges dominate a use (correlated values). */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"

#include <stdlib.h>
#include <string.h>

/* A PHI whose facts keep changing widens the bounds that moved to its
 * type's limits after WIDEN_AFTER changes and gives up every fact after
 * GIVE_UP_AFTER (bits are lost one at a time); after ROUND_LIMIT sweeps a
 * changing PHI gives up at once, and after SETTLE_LIMIT any changing value
 * does, so the sweeps end.  NARROW_ROUNDS sweeps then recompute the
 * facts widening forced from the others, and what they feed, taking back
 * what widening lost.  Without a cycle one sweep in reverse postorder is
 * the fixpoint (each value's operands and guards come before it), and
 * without widening nothing needs taking back.  Conditions nest through
 * REFINE_DEPTH ANDs, ORs and negations, a compared value through
 * CHAIN_DEPTH additions of constants and extensions, a switch's default
 * excludes its cases at the selector's range ends over up to
 * DEFAULT_EXCLUSION_ROUNDS passes over them, and a table load reads up to
 * TABLE_ELEMENT_LIMIT elements.  A value's facts where a block runs take
 * the GUARD_LIMIT nearest guards on it that dominate the block, reached
 * within GUARD_SEARCH_LIMIT steps, so a query costs a binary search and a
 * few steps however many guards test the value. */
enum {
    WIDEN_AFTER = 2,
    GIVE_UP_AFTER = 6,
    ROUND_LIMIT = 24,
    SETTLE_LIMIT = 2 * ROUND_LIMIT,
    NARROW_ROUNDS = 2,
    REFINE_DEPTH = 4,
    CHAIN_DEPTH = 2,
    DEFAULT_EXCLUSION_ROUNDS = 4,
    TABLE_ELEMENT_LIMIT = 4096,
    GUARD_LIMIT = 16,
    GUARD_SEARCH_LIMIT = 64,
};

/* The condition the only edge into a block from outside the region it
 * dominates gives: a two-way branch's condition and outcome, a switch
 * selector equal to one case's value, or a selector none of a switch's
 * cases (its default). */
typedef struct {
    const anvil_value_t *condition;
    const anvil_value_t *case_value;
    const anvil_instr_t *default_of;
    bool outcome;
    bool present;
} guard_t;

struct anvil_value_facts {
    anvil_func_t *func;
    const anvil_def_use_t *uses;
    const anvil_opt_cfg_t *cfg;
    anvil_int_facts_t *facts;
    size_t *block_of;
    size_t *block_first;
    size_t *block_end;
    anvil_dominator_tree_t tree;
    guard_t *guards;
    guard_t *edge_guards;
    size_t *edge_of_source;
    size_t *record_offsets;
    size_t *records;
    size_t *record_parents;
    size_t keys;
    /* The instructions solved (anvil_opt_value_facts_for), NULL for all;
     * every other value is unknown. */
    unsigned char *solved;
};

static int64_t signed_lowest(unsigned width)
{
    int64_t lowest, highest;
    anvil_opt_int_limits(width, false, &lowest, &highest);
    return lowest;
}

static int64_t signed_highest(unsigned width)
{
    int64_t lowest, highest;
    anvil_opt_int_limits(width, false, &lowest, &highest);
    return highest;
}

/* Nothing known of a `width`-bit value (of a 64-bit one for width 0, a
 * value without an integer width). */
static anvil_int_facts_t full_facts(unsigned width)
{
    if (!width)
        width = 64;
    return (anvil_int_facts_t){ .umax = anvil_opt_width_mask(width), .smin = signed_lowest(width), .smax = signed_highest(width) };
}

static anvil_int_facts_t empty_facts(void)
{
    return (anvil_int_facts_t){ .umin = 1, .umax = 0, .smin = 1, .smax = 0 };
}

static bool is_empty(anvil_int_facts_t facts)
{
    return facts.umin > facts.umax || facts.smin > facts.smax || (facts.zero & facts.one);
}

anvil_int_facts_t anvil_opt_facts_constant(uint64_t value, unsigned width)
{
    uint64_t mask = anvil_opt_width_mask(width);
    value &= mask;
    int64_t as_signed = anvil_opt_sign_extend(value, width);
    return (anvil_int_facts_t){ .zero = ~value & mask, .one = value, .umin = value, .umax = value, .smin = as_signed, .smax = as_signed };
}

bool anvil_opt_facts_is_constant(anvil_int_facts_t facts, uint64_t *value)
{
    if (is_empty(facts) || facts.umin != facts.umax)
        return false;
    *value = facts.umin;
    return true;
}

static uint64_t umax_of(uint64_t a, uint64_t b)
{
    return a > b ? a : b;
}

static uint64_t umin_of(uint64_t a, uint64_t b)
{
    return a < b ? a : b;
}

static int64_t smax_of(int64_t a, int64_t b)
{
    return a > b ? a : b;
}

static int64_t smin_of(int64_t a, int64_t b)
{
    return a < b ? a : b;
}

static bool same_facts(anvil_int_facts_t left, anvil_int_facts_t right)
{
    if (is_empty(left) || is_empty(right))
        return is_empty(left) == is_empty(right);
    return left.zero == right.zero && left.one == right.one && left.umin == right.umin && left.umax == right.umax && left.smin == right.smin &&
           left.smax == right.smax;
}

/* Each part tightened by the others: the bits bound both orders, each
 * order the other where its range keeps one sign, and the bits both
 * unsigned bounds share above their first difference are known.  A
 * round that changes nothing ends it: the next would not either, and
 * nothing known tightens nothing. */
static anvil_int_facts_t reconcile(anvil_int_facts_t facts, unsigned width)
{
    uint64_t mask = anvil_opt_width_mask(width);
    uint64_t sign = anvil_opt_sign_bit(width);
    if (!facts.zero && !facts.one && !facts.umin && facts.umax == mask && facts.smin == signed_lowest(width) && facts.smax == signed_highest(width))
        return facts;
    for (int round = 0; round < 2; round++) {
        if (is_empty(facts))
            return empty_facts();
        anvil_int_facts_t before = facts;
        uint64_t highest = ~facts.zero & mask;
        facts.umin = umax_of(facts.umin, facts.one);
        facts.umax = umin_of(facts.umax, highest);
        facts.smin = smax_of(facts.smin, anvil_opt_sign_extend(facts.one | (facts.zero & sign ? 0 : sign), width));
        facts.smax = smin_of(facts.smax, anvil_opt_sign_extend(facts.one & sign ? highest : highest & ~sign, width));
        if (facts.umin > facts.umax)
            return empty_facts();
        if (facts.umax < sign) {
            facts.smin = smax_of(facts.smin, (int64_t)facts.umin);
            facts.smax = smin_of(facts.smax, (int64_t)facts.umax);
        } else if (facts.umin >= sign) {
            facts.smin = smax_of(facts.smin, anvil_opt_sign_extend(facts.umin, width));
            facts.smax = smin_of(facts.smax, anvil_opt_sign_extend(facts.umax, width));
        }
        if (facts.smin > facts.smax)
            return empty_facts();
        if (facts.smin >= 0) {
            facts.umin = umax_of(facts.umin, (uint64_t)facts.smin);
            facts.umax = umin_of(facts.umax, (uint64_t)facts.smax);
        } else if (facts.smax < 0) {
            facts.umin = umax_of(facts.umin, (uint64_t)facts.smin & mask);
            facts.umax = umin_of(facts.umax, (uint64_t)facts.smax & mask);
        }
        if (facts.umin > facts.umax)
            return empty_facts();
        uint64_t shared = mask & ~anvil_opt_width_mask(anvil_bit_length(facts.umin ^ facts.umax));
        facts.one |= facts.umin & shared;
        facts.zero |= ~facts.umin & shared;
        if (same_facts(before, facts))
            break;
    }
    return is_empty(facts) ? empty_facts() : facts;
}

static anvil_int_facts_t join_facts(anvil_int_facts_t left, anvil_int_facts_t right, unsigned width)
{
    if (is_empty(left))
        return right;
    if (is_empty(right))
        return left;
    anvil_int_facts_t joined = { .zero = left.zero & right.zero, .one = left.one & right.one, .umin = umin_of(left.umin, right.umin),
                                 .umax = umax_of(left.umax, right.umax), .smin = smin_of(left.smin, right.smin), .smax = smax_of(left.smax, right.smax) };
    return reconcile(joined, width);
}

static anvil_int_facts_t meet_facts(anvil_int_facts_t left, anvil_int_facts_t right, unsigned width)
{
    if (is_empty(left) || is_empty(right))
        return empty_facts();
    anvil_int_facts_t met = { .zero = left.zero | right.zero, .one = left.one | right.one, .umin = umax_of(left.umin, right.umin),
                              .umax = umin_of(left.umax, right.umax), .smin = smax_of(left.smin, right.smin), .smax = smin_of(left.smax, right.smax) };
    return reconcile(met, width);
}

/* `next`, a join of `previous` with new facts, with each bound that moved
 * at its type's limit and the bits above the bound's first changed bit
 * forgotten (the bounds gave them); low bits the rules prove stay. */
static anvil_int_facts_t widen(anvil_int_facts_t previous, anvil_int_facts_t next, unsigned width)
{
    if (is_empty(previous))
        return next;
    uint64_t mask = anvil_opt_width_mask(width);
    uint64_t forget = 0;
    if (next.umin < previous.umin) {
        forget |= mask & ~anvil_opt_width_mask(anvil_bit_length(next.umin ^ previous.umin) - 1);
        next.umin = 0;
    }
    if (next.umax > previous.umax) {
        forget |= mask & ~anvil_opt_width_mask(anvil_bit_length(next.umax ^ previous.umax) - 1);
        next.umax = mask;
    }
    if (next.smin < previous.smin) {
        forget |= mask & ~anvil_opt_width_mask(anvil_bit_length(((uint64_t)next.smin ^ (uint64_t)previous.smin) & mask) - 1);
        next.smin = signed_lowest(width);
    }
    if (next.smax > previous.smax) {
        forget |= mask & ~anvil_opt_width_mask(anvil_bit_length(((uint64_t)next.smax ^ (uint64_t)previous.smax) & mask) - 1);
        next.smax = signed_highest(width);
    }
    next.zero &= ~forget;
    next.one &= ~forget;
    return reconcile(next, width);
}

/* a + b, or a - b, in `width` bits: *result the wrapped value; returns
 * how the exact value left the unsigned range (1 above, -1 below, 0 in). */
static int unsigned_sum(uint64_t a, uint64_t b, unsigned width, bool subtract, uint64_t *result)
{
    uint64_t mask = anvil_opt_width_mask(width);
    if (subtract) {
        *result = (a - b) & mask;
        return a < b ? -1 : 0;
    }
    *result = (a + b) & mask;
    return (width >= 64 ? a + b < a : ((a + b) >> width) != 0) ? 1 : 0;
}

/* The same in the signed order. */
static int signed_sum(int64_t a, int64_t b, unsigned width, bool subtract, int64_t *result)
{
    *result = anvil_opt_sign_extend(subtract ? (uint64_t)a - (uint64_t)b : (uint64_t)a + (uint64_t)b, width);
    if (width < 64) {
        int64_t exact = subtract ? a - b : a + b;
        return exact > signed_highest(width) ? 1 : exact < signed_lowest(width) ? -1 : 0;
    }
    if (!subtract)
        return b > 0 && a > INT64_MAX - b ? 1 : b < 0 && a < INT64_MIN - b ? -1 : 0;
    return b < 0 && a > INT64_MAX + b ? 1 : b > 0 && a < INT64_MIN + b ? -1 : 0;
}

/* a * b in `width` bits when the exact product fits the unsigned range. */
static bool unsigned_product(uint64_t a, uint64_t b, unsigned width, uint64_t *result)
{
    if (a && b > anvil_opt_width_mask(width) / a)
        return false;
    *result = a * b;
    return true;
}

/* The signed product, saturated at the type's limits: returns how the
 * exact value left the range (1 above, -1 below, 0 in). */
static int signed_product(int64_t a, int64_t b, unsigned width, int64_t *result)
{
    *result = 0;
    if (!a || !b)
        return 0;
    bool negative = (a < 0) != (b < 0);
    uint64_t magnitude_a = anvil_opt_magnitude(a);
    uint64_t magnitude_b = anvil_opt_magnitude(b);
    uint64_t limit = negative ? (uint64_t)signed_highest(width) + 1 : (uint64_t)signed_highest(width);
    if (magnitude_a > limit / magnitude_b) {
        *result = negative ? signed_lowest(width) : signed_highest(width);
        return negative ? -1 : 1;
    }
    uint64_t magnitude = magnitude_a * magnitude_b;
    *result = negative ? (int64_t)(0 - magnitude) : (int64_t)magnitude;
    return 0;
}

static int64_t shift_right_signed(int64_t value, unsigned shift)
{
    return value < 0 ? ~(~value >> shift) : value >> shift;
}

/* Bounds of a + b or a - b: exact where both ends of the range leave the
 * type's range alike (both wrap once, or neither), clamped where the
 * operation is no-wrap in that order (an exact value beyond it is
 * undefined), otherwise unknown. */
static anvil_int_facts_t sum_bounds(anvil_int_facts_t a, anvil_int_facts_t b, unsigned width, bool subtract, bool no_wrap_unsigned, bool no_wrap_signed)
{
    anvil_int_facts_t result = full_facts(width);
    uint64_t low, high;
    int low_out = unsigned_sum(a.umin, subtract ? b.umax : b.umin, width, subtract, &low);
    int high_out = unsigned_sum(a.umax, subtract ? b.umin : b.umax, width, subtract, &high);
    if (low_out == high_out) {
        result.umin = low;
        result.umax = high;
    } else if (no_wrap_unsigned && low_out <= 0 && high_out >= 0) {
        result.umin = low_out < 0 ? 0 : low;
        result.umax = high_out > 0 ? anvil_opt_width_mask(width) : high;
    }
    int64_t signed_low, signed_high;
    low_out = signed_sum(a.smin, subtract ? b.smax : b.smin, width, subtract, &signed_low);
    high_out = signed_sum(a.smax, subtract ? b.smin : b.smax, width, subtract, &signed_high);
    if (low_out == high_out) {
        result.smin = signed_low;
        result.smax = signed_high;
    } else if (no_wrap_signed && low_out <= 0 && high_out >= 0) {
        result.smin = low_out < 0 ? signed_lowest(width) : signed_low;
        result.smax = high_out > 0 ? signed_highest(width) : signed_high;
    }
    return result;
}

/* Bounds of a * b: exact without overflow, clamped for a no-wrap product
 * (the extremes of a product over a box are at its corners). */
static anvil_int_facts_t product_bounds(anvil_int_facts_t a, anvil_int_facts_t b, unsigned width, bool square, bool no_wrap_unsigned, bool no_wrap_signed)
{
    anvil_int_facts_t result = full_facts(width);
    uint64_t low = 0, high = 0;
    if (unsigned_product(a.umax, b.umax, width, &high)) {
        (void)unsigned_product(a.umin, b.umin, width, &low);
        result.umin = low;
        result.umax = high;
    } else if (no_wrap_unsigned) {
        result.umin = unsigned_product(a.umin, b.umin, width, &low) ? low : anvil_opt_width_mask(width);
    }
    int64_t corners[4];
    int outside = 0;
    outside |= signed_product(a.smin, b.smin, width, &corners[0]) != 0;
    outside |= signed_product(a.smin, b.smax, width, &corners[1]) != 0;
    outside |= signed_product(a.smax, b.smin, width, &corners[2]) != 0;
    outside |= signed_product(a.smax, b.smax, width, &corners[3]) != 0;
    if (!outside || no_wrap_signed) {
        result.smin = corners[0];
        result.smax = corners[0];
        for (int k = 1; k < 4; k++) {
            result.smin = smin_of(result.smin, corners[k]);
            result.smax = smax_of(result.smax, corners[k]);
        }
        /* x * x of a range holding 0 is at least 0. */
        if (square && a.smin < 0 && a.smax > 0)
            result.smin = 0;
    }
    return result;
}

/* Bounds of a / b, truncating toward zero: monotone in a for a divisor of
 * one sign, so the extremes come from a's ends and the ends of each sign's
 * part of b (a zero divisor is undefined, MIN / -1 too: taken as MAX). */
static anvil_int_facts_t quotient_bounds(anvil_op_t op, anvil_int_facts_t a, anvil_int_facts_t b, unsigned width)
{
    anvil_int_facts_t result = full_facts(width);
    if (op == ANVIL_OP_UDIV) {
        result.umin = b.umax ? a.umin / b.umax : 0;
        result.umax = a.umax / (b.umin ? b.umin : 1);
        return result;
    }
    int64_t divisors[4];
    size_t count = 0;
    if (b.smin != 0)
        divisors[count++] = b.smin;
    if (b.smax != 0)
        divisors[count++] = b.smax;
    if (b.smin < 1 && b.smax >= 1)
        divisors[count++] = 1;
    if (b.smin <= -1 && b.smax > -1)
        divisors[count++] = -1;
    if (!count)
        return result;
    int64_t dividends[2] = { a.smin, a.smax };
    bool first = true;
    for (size_t d = 0; d < count; d++) {
        for (size_t n = 0; n < 2; n++) {
            int64_t quotient = dividends[n] == signed_lowest(width) && divisors[d] == -1 ? signed_highest(width) : dividends[n] / divisors[d];
            result.smin = first ? quotient : smin_of(result.smin, quotient);
            result.smax = first ? quotient : smax_of(result.smax, quotient);
            first = false;
        }
    }
    return result;
}

/* Bounds of a % b: below the divisor, of the dividend's sign (truncated),
 * and the dividend itself when it is smaller than every divisor. */
static anvil_int_facts_t remainder_bounds(anvil_op_t op, anvil_int_facts_t a, anvil_int_facts_t b, unsigned width)
{
    anvil_int_facts_t result = full_facts(width);
    if (op == ANVIL_OP_UMOD) {
        if (a.umax < b.umin)
            return a;
        result.umin = 0;
        result.umax = b.umax ? umin_of(a.umax, b.umax - 1) : a.umax;
        return result;
    }
    uint64_t largest_b = umax_of(anvil_opt_magnitude(b.smin), anvil_opt_magnitude(b.smax));
    uint64_t smallest_b = b.smin > 0 ? (uint64_t)b.smin : b.smax < 0 ? anvil_opt_magnitude(b.smax) : 1;
    uint64_t largest_a = umax_of(anvil_opt_magnitude(a.smin), anvil_opt_magnitude(a.smax));
    if (largest_a < smallest_b)
        return a;
    if (!largest_b)
        return result;
    int64_t bound = (int64_t)(largest_b - 1);
    result.smin = a.smin >= 0 ? 0 : smax_of(a.smin, -bound);
    result.smax = a.smax <= 0 ? 0 : smin_of(a.smax, bound);
    return result;
}

/* Bounds of a shift whose count lies in `count` (a count at or above the
 * width is undefined, so only those below count). */
static anvil_int_facts_t shift_bounds(anvil_op_t op, anvil_int_facts_t a, anvil_int_facts_t count, unsigned width)
{
    anvil_int_facts_t result = full_facts(width);
    if (count.umin >= width)
        return result;
    unsigned low = (unsigned)count.umin;
    unsigned high = (unsigned)umin_of(count.umax, width - 1);
    uint64_t mask = anvil_opt_width_mask(width);
    switch (op) {
    case ANVIL_OP_SHL:
        if (((a.umax << high) & mask) >> high == a.umax) {
            result.umin = (a.umin << low) & mask;
            result.umax = (a.umax << high) & mask;
        }
        return result;
    case ANVIL_OP_SHR:
        result.umin = a.umin >> high;
        result.umax = a.umax >> low;
        return result;
    case ANVIL_OP_SAR:
        result.smin = shift_right_signed(a.smin, a.smin < 0 ? low : high);
        result.smax = shift_right_signed(a.smax, a.smax < 0 ? high : low);
        return result;
    default:
        return result;
    }
}

/* Bits of a + b (a - b, which is a + ~b + 1).  The largest sum the
 * operands allow (every unknown bit one) and the smallest (every unknown
 * bit zero) carry into a position exactly as every sum does wherever the
 * carry is known: there both agree with the operands' known bits, so a
 * position is known where both operand bits and its incoming carry are. */
static anvil_int_facts_t sum_bits(anvil_int_facts_t left, anvil_int_facts_t right, unsigned width, bool subtract)
{
    uint64_t mask = anvil_opt_width_mask(width);
    if (subtract)
        right = (anvil_int_facts_t){ .zero = right.one, .one = right.zero };
    uint64_t carry = subtract ? 1 : 0;
    uint64_t largest = ((~left.zero & mask) + (~right.zero & mask) + carry) & mask;
    uint64_t smallest = (left.one + right.one + carry) & mask;
    uint64_t carry_zero = ~(largest ^ left.zero ^ right.zero) & mask;
    uint64_t carry_one = (smallest ^ left.one ^ right.one) & mask;
    uint64_t known = (left.zero | left.one) & (right.zero | right.one) & (carry_zero | carry_one);
    anvil_int_facts_t result = full_facts(width);
    result.zero = ~largest & known;
    result.one = smallest & known;
    return result;
}

/* Bits of a * b: the low bits of a product depend only on its operands'
 * low bits, so as many as both operands know are known, and the trailing
 * zeros add up; a square has bit 1 clear (x * x is 0 or 1 modulo 4) and
 * bit 0 of x. */
static anvil_int_facts_t product_bits(anvil_int_facts_t left, anvil_int_facts_t right, unsigned width, bool square)
{
    anvil_int_facts_t result = full_facts(width);
    unsigned known = (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTTZ, ~(left.zero | left.one), width);
    unsigned right_known = (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTTZ, ~(right.zero | right.one), width);
    known = known < right_known ? known : right_known;
    uint64_t low = anvil_opt_width_mask(known);
    uint64_t product = left.one * right.one;
    result.one |= product & low;
    result.zero |= ~product & low;
    unsigned zeros = (unsigned)(anvil_opt_bit_operation(ANVIL_OP_CTTZ, ~left.zero, width) + anvil_opt_bit_operation(ANVIL_OP_CTTZ, ~right.zero, width));
    result.zero |= anvil_opt_width_mask(zeros < width ? zeros : width);
    if (square && width >= 2) {
        result.zero |= 2;
        result.zero |= left.zero & 1;
        result.one |= left.one & 1;
    }
    result.zero &= ~result.one;
    return result;
}

/* Bits of a shift by a constant count. */
static anvil_int_facts_t shift_bits(anvil_op_t op, anvil_int_facts_t left, unsigned shift, unsigned width)
{
    uint64_t mask = anvil_opt_width_mask(width);
    anvil_int_facts_t result = full_facts(width);
    if (!shift)
        return left;
    if (op == ANVIL_OP_SHL) {
        result.zero = ((left.zero << shift) | anvil_opt_width_mask(shift)) & mask;
        result.one = (left.one << shift) & mask;
        return result;
    }
    uint64_t upper = mask & ~anvil_opt_width_mask(width - shift);
    result.zero = left.zero >> shift;
    result.one = left.one >> shift;
    if (op == ANVIL_OP_SHR || (left.zero & anvil_opt_sign_bit(width)))
        result.zero |= upper;
    else if (left.one & anvil_opt_sign_bit(width))
        result.one |= upper;
    return result;
}

/* The bits of a count at most `most`: every bit above its highest one is
 * zero. */
static anvil_int_facts_t count_facts(unsigned least, unsigned most, unsigned width)
{
    anvil_int_facts_t result = full_facts(width);
    result.zero = anvil_opt_width_mask(width) & ~anvil_opt_width_mask(anvil_bit_length(most));
    result.umin = least;
    result.umax = most;
    return result;
}

/* CTPOP counts between the bits known one and those that may be set,
 * CTLZ between the zeros above the largest and the smallest value, CTTZ
 * at most the zeros below a known one bit; BSWAP moves each byte's facts
 * with it. */
static anvil_int_facts_t bit_operation_facts(anvil_op_t op, anvil_int_facts_t left, unsigned width)
{
    uint64_t mask = anvil_opt_width_mask(width);
    uint64_t maybe = mask & ~left.zero;
    switch (op) {
    case ANVIL_OP_CTPOP:
        return count_facts((unsigned)anvil_opt_bit_operation(ANVIL_OP_CTPOP, left.one, width), (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTPOP, maybe, width),
                           width);
    case ANVIL_OP_CTLZ:
        return count_facts((unsigned)anvil_opt_bit_operation(ANVIL_OP_CTLZ, left.umax, width), (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTLZ, left.umin, width),
                           width);
    case ANVIL_OP_CTTZ:
        return count_facts(0, left.one ? (unsigned)anvil_opt_bit_operation(ANVIL_OP_CTTZ, left.one, width) : width, width);
    case ANVIL_OP_BSWAP: {
        anvil_int_facts_t result = full_facts(width);
        result.zero = anvil_opt_bit_operation(ANVIL_OP_BSWAP, left.zero, width);
        result.one = anvil_opt_bit_operation(ANVIL_OP_BSWAP, left.one, width);
        return result;
    }
    default:
        return full_facts(width);
    }
}

/* Whether every step over `type` is a whole number of `element`s: an
 * integer of its size, or arrays of them. */
static bool steps_over(anvil_type_t *type, const anvil_type_t *element)
{
    while (type && type->kind == ANVIL_TYPE_ARRAY)
        type = type->data.array.elem;
    return type && anvil_type_is_integer(type) && type->size == element->size;
}

/* Joins into `facts` every integer of `init` (elements an aggregate leaves
 * out are zero, and anvil_const_zero is zero throughout); false for other
 * content or past the budget. */
static bool initializer_facts(const anvil_value_t *init, unsigned width, anvil_int_facts_t *facts, size_t *budget)
{
    if (init->kind == ANVIL_VAL_CONST_ZERO) {
        *facts = join_facts(*facts, anvil_opt_facts_constant(0, width), width);
        return true;
    }
    if (init->kind == ANVIL_VAL_CONST_INT) {
        if (!*budget)
            return false;
        (*budget)--;
        *facts = join_facts(*facts, anvil_opt_facts_constant(init->data.u, width), width);
        return true;
    }
    if (init->kind != ANVIL_VAL_CONST_ARRAY || init->type->kind != ANVIL_TYPE_ARRAY)
        return false;
    for (size_t element = 0; element < init->data.aggregate.num_elements; element++)
        if (!initializer_facts(init->data.aggregate.elements[element], width, facts, budget))
            return false;
    if (init->data.aggregate.num_elements < init->type->data.array.count)
        *facts = join_facts(*facts, anvil_opt_facts_constant(0, width), width);
    return true;
}

/* A load from a read-only global this module defines, through GEPs that
 * step over whole elements of the loaded type: whatever the indices (an
 * access in bounds), it reads one element, so what every element shares
 * (a table of nibbles reads values below 16). */
static anvil_int_facts_t table_facts(const anvil_instr_t *load, unsigned width)
{
    anvil_int_facts_t unknown = full_facts(width);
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
    anvil_int_facts_t facts = empty_facts();
    size_t budget = TABLE_ELEMENT_LIMIT;
    return initializer_facts(pointer->data.global.init, width, &facts, &budget) && !is_empty(facts) ? facts : unknown;
}

static size_t key_of(const anvil_value_facts_t *state, const anvil_value_t *value)
{
    if (value->kind == ANVIL_VAL_PARAM)
        return value->data.param.func == state->func && value->data.param.index < state->func->num_params ? state->uses->count + value->data.param.index
                                                                                                          : SIZE_MAX;
    if (value->kind != ANVIL_VAL_INSTR)
        return SIZE_MAX;
    return anvil_def_use_definition(state->uses, value);
}

anvil_int_facts_t anvil_opt_facts_of(const anvil_value_facts_t *state, const anvil_value_t *value)
{
    unsigned width = anvil_opt_int_width(value);
    if (value->kind == ANVIL_VAL_CONST_INT)
        return anvil_opt_facts_constant(value->data.u, width);
    if (value->kind == ANVIL_VAL_INSTR) {
        size_t definition = anvil_def_use_definition(state->uses, value);
        if (definition != SIZE_MAX)
            return state->facts[definition];
    }
    return full_facts(width);
}

static bool dominates(const anvil_value_facts_t *state, size_t dominator, size_t block)
{
    return anvil_dominator_tree_dominates(&state->tree, dominator, block);
}

/* What `x op y` holding requires of x, y having facts `other`. */
static anvil_int_facts_t compare_constraint(anvil_op_t op, anvil_int_facts_t other, unsigned width)
{
    anvil_int_facts_t constraint = full_facts(width);
    if (is_empty(other))
        return empty_facts();
    switch (op) {
    case ANVIL_OP_CMP_EQ:
        return other;
    case ANVIL_OP_CMP_ULT:
        if (!other.umax)
            return empty_facts();
        constraint.umax = other.umax - 1;
        break;
    case ANVIL_OP_CMP_ULE:
        constraint.umax = other.umax;
        break;
    case ANVIL_OP_CMP_UGT:
        if (other.umin == anvil_opt_width_mask(width))
            return empty_facts();
        constraint.umin = other.umin + 1;
        break;
    case ANVIL_OP_CMP_UGE:
        constraint.umin = other.umin;
        break;
    case ANVIL_OP_CMP_LT:
        if (other.smax == signed_lowest(width))
            return empty_facts();
        constraint.smax = other.smax - 1;
        break;
    case ANVIL_OP_CMP_LE:
        constraint.smax = other.smax;
        break;
    case ANVIL_OP_CMP_GT:
        if (other.smin == signed_highest(width))
            return empty_facts();
        constraint.smin = other.smin + 1;
        break;
    case ANVIL_OP_CMP_GE:
        constraint.smin = other.smin;
        break;
    default:
        break;
    }
    return reconcile(constraint, width);
}

/* `facts` without the value `excluded` where it is an end of a range. */
static anvil_int_facts_t exclude_value(anvil_int_facts_t facts, uint64_t excluded, unsigned width)
{
    if (is_empty(facts))
        return facts;
    excluded &= anvil_opt_width_mask(width);
    int64_t as_signed = anvil_opt_sign_extend(excluded, width);
    if (facts.umin == excluded && facts.umax == excluded)
        return empty_facts();
    if (facts.umin == excluded)
        facts.umin++;
    else if (facts.umax == excluded)
        facts.umax--;
    if (facts.smin == as_signed && facts.smin < facts.smax)
        facts.smin++;
    else if (facts.smax == as_signed && facts.smin < facts.smax)
        facts.smax--;
    return reconcile(facts, width);
}

/* Narrows `facts` of `value` by what `operand` (`value` itself, or a
 * value computed from it) satisfying `constraint` requires; for `x != y`
 * the constraint is y's facts (`excluded` set), whose one value x
 * cannot have. */
static anvil_int_facts_t through_chain(anvil_int_facts_t facts, const anvil_value_t *value, const anvil_value_t *operand, anvil_int_facts_t constraint,
                                       bool excluded, unsigned depth)
{
    unsigned width = anvil_opt_int_width(operand);
    if (operand == value) {
        uint64_t single;
        if (!excluded)
            return meet_facts(facts, constraint, width);
        return anvil_opt_facts_is_constant(constraint, &single) ? exclude_value(facts, single, width) : facts;
    }
    if (excluded || depth >= CHAIN_DEPTH || operand->kind != ANVIL_VAL_INSTR || !width)
        return facts;
    const anvil_instr_t *instr = operand->data.instr;
    switch (instr->op) {
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB: {
        /* x + k satisfying c: x satisfies c - k (where the bounds shift
         * without wrapping apart); k - x is left alone. */
        size_t side = instr->operands[1]->kind == ANVIL_VAL_CONST_INT ? 0 : 1;
        if (instr->operands[1 - side]->kind != ANVIL_VAL_CONST_INT || (instr->op == ANVIL_OP_SUB && side == 1))
            return facts;
        anvil_int_facts_t step = anvil_opt_facts_constant(instr->operands[1 - side]->data.u, width);
        anvil_int_facts_t shifted = sum_bounds(constraint, step, width, instr->op == ANVIL_OP_ADD, false, false);
        return through_chain(facts, value, instr->operands[side], reconcile(shifted, width), false, depth + 1);
    }
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_SEXT: {
        const anvil_value_t *source = instr->operands[0];
        unsigned narrow = anvil_opt_int_width(source);
        if (!narrow)
            return facts;
        anvil_int_facts_t narrowed = full_facts(narrow);
        if (instr->op == ANVIL_OP_ZEXT) {
            if (constraint.umin > anvil_opt_width_mask(narrow))
                return through_chain(facts, value, source, empty_facts(), false, depth + 1);
            narrowed.umin = constraint.umin;
            narrowed.umax = umin_of(constraint.umax, anvil_opt_width_mask(narrow));
        } else {
            if (constraint.smin > signed_highest(narrow) || constraint.smax < signed_lowest(narrow))
                return through_chain(facts, value, source, empty_facts(), false, depth + 1);
            narrowed.smin = smax_of(constraint.smin, signed_lowest(narrow));
            narrowed.smax = smin_of(constraint.smax, signed_highest(narrow));
        }
        return through_chain(facts, value, source, reconcile(narrowed, narrow), false, depth + 1);
    }
    case ANVIL_OP_AND: {
        /* (x & m) == c: the bits of m in x are c's. */
        size_t side = instr->operands[1]->kind == ANVIL_VAL_CONST_INT ? 0 : 1;
        uint64_t single;
        if (instr->operands[1 - side]->kind != ANVIL_VAL_CONST_INT || !anvil_opt_facts_is_constant(constraint, &single))
            return facts;
        uint64_t mask = instr->operands[1 - side]->data.u & anvil_opt_width_mask(width);
        anvil_int_facts_t bits = full_facts(width);
        if (single & ~mask)
            bits = empty_facts();
        else {
            bits.one = single & mask;
            bits.zero = ~single & mask;
        }
        return through_chain(facts, value, instr->operands[side], reconcile(bits, width), false, depth + 1);
    }
    default:
        return facts;
    }
}

static anvil_int_facts_t refine(const anvil_value_facts_t *state, anvil_int_facts_t facts, const anvil_value_t *value, const anvil_value_t *condition,
                                bool outcome, unsigned depth)
{
    if (condition == value)
        return meet_facts(facts, anvil_opt_facts_constant(outcome, 1), 1);
    if (depth >= REFINE_DEPTH || condition->kind != ANVIL_VAL_INSTR || condition->type->kind != ANVIL_TYPE_I1)
        return facts;
    const anvil_instr_t *instr = condition->data.instr;
    switch (instr->op) {
    case ANVIL_OP_AND:
    case ANVIL_OP_OR:
        if ((instr->op == ANVIL_OP_AND) == outcome) {
            facts = refine(state, facts, value, instr->operands[0], outcome, depth + 1);
            facts = refine(state, facts, value, instr->operands[1], outcome, depth + 1);
        }
        return facts;
    case ANVIL_OP_NOT:
        return refine(state, facts, value, instr->operands[0], !outcome, depth + 1);
    case ANVIL_OP_XOR:
        for (size_t side = 0; side < 2; side++)
            if (instr->operands[1 - side]->kind == ANVIL_VAL_CONST_INT)
                return refine(state, facts, value, instr->operands[side], outcome != (instr->operands[1 - side]->data.u & 1), depth + 1);
        return facts;
    default:
        break;
    }
    if (!anvil_op_is_compare(instr->op) || instr->num_operands != 2 || !anvil_opt_int_width(instr->operands[0]))
        return facts;
    anvil_op_t op = instr->op;
    anvil_fcmp_pred_t unused;
    if (!outcome && !anvil_opt_inverse_compare(instr->op, ANVIL_FCMP_FALSE, &op, &unused))
        return facts;
    unsigned width = anvil_opt_int_width(instr->operands[0]);
    for (size_t side = 0; side < 2; side++) {
        anvil_op_t facing = side ? anvil_op_swapped_compare(op) : op;
        if (facing == ANVIL_OP_NOP)
            return facts;
        anvil_int_facts_t other = anvil_opt_facts_of(state, instr->operands[1 - side]);
        bool excluded = facing == ANVIL_OP_CMP_NE;
        anvil_int_facts_t constraint = excluded ? other : compare_constraint(facing, other, width);
        facts = through_chain(facts, value, instr->operands[side], constraint, excluded, 0);
    }
    return facts;
}

/* `facts` of a switch selector `value` on the switch's default edge:
 * none of the cases, which narrows its range where cases sit at its
 * ends. */
static anvil_int_facts_t exclude_cases(anvil_int_facts_t facts, const anvil_value_t *value, const anvil_instr_t *term)
{
    if (term->operands[0] != value)
        return facts;
    unsigned width = anvil_opt_int_width(value);
    for (int round = 0; round < DEFAULT_EXCLUSION_ROUNDS; round++) {
        anvil_int_facts_t before = facts;
        for (size_t index = 0; index < term->num_switch_cases; index++)
            facts = exclude_value(facts, term->operands[index + 1]->data.u, width);
        if (same_facts(before, facts))
            break;
    }
    return facts;
}

static anvil_int_facts_t refine_by_guard(const anvil_value_facts_t *state, anvil_int_facts_t facts, const anvil_value_t *value, const guard_t *guard)
{
    if (guard->default_of)
        return exclude_cases(facts, value, guard->default_of);
    if (guard->case_value)
        return through_chain(facts, value, guard->condition, anvil_opt_facts_of(state, guard->case_value), false, 0);
    return refine(state, facts, value, guard->condition, guard->outcome, 0);
}

anvil_int_facts_t anvil_opt_facts_refine(const anvil_value_facts_t *state, anvil_int_facts_t facts, const anvil_value_t *value,
                                         const anvil_value_t *condition, bool outcome)
{
    return refine(state, facts, value, condition, outcome, 0);
}

/* A value's records hold the blocks whose guards test it in dominator-tree
 * preorder, each with the nearest record whose block dominates it (its
 * parent).  The last record entered before `block` is the deepest one
 * dominating it or a descendant of that one, so its parents lead to every
 * dominating record, nearest first; they are applied outermost first. */
static anvil_int_facts_t facts_in(const anvil_value_facts_t *state, const anvil_value_t *value, size_t block)
{
    size_t key = key_of(state, value);
    anvil_int_facts_t facts = key < state->uses->count ? state->facts[key] : anvil_opt_facts_of(state, value);
    if (key == SIZE_MAX || block >= state->cfg->count || state->tree.enter[block] == SIZE_MAX)
        return facts;
    size_t entered = state->tree.enter[block];
    size_t low = state->record_offsets[key];
    size_t high = state->record_offsets[key + 1];
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (state->tree.enter[state->records[middle]] <= entered)
            low = middle + 1;
        else
            high = middle;
    }
    if (low == state->record_offsets[key])
        return facts;
    size_t nearest[GUARD_LIMIT];
    size_t found = 0;
    size_t record = low - 1;
    for (unsigned step = 0; record != SIZE_MAX && step < GUARD_SEARCH_LIMIT && !dominates(state, state->records[record], block); step++)
        record = state->record_parents[record];
    for (; record != SIZE_MAX && found < GUARD_LIMIT && dominates(state, state->records[record], block); record = state->record_parents[record])
        nearest[found++] = state->records[record];
    while (found)
        facts = refine_by_guard(state, facts, value, &state->guards[nearest[--found]]);
    return facts;
}

anvil_int_facts_t anvil_opt_facts_at(const anvil_value_facts_t *state, const anvil_value_t *value, const anvil_block_t *block)
{
    return facts_in(state, value, anvil_opt_cfg_index(state->cfg, block));
}

/* `value`'s facts on predecessor edge `edge` of the CFG (an index into its
 * predecessor lists): where its source runs, refined by its guard. */
static anvil_int_facts_t facts_on_edge(const anvil_value_facts_t *state, const anvil_value_t *value, size_t edge)
{
    anvil_int_facts_t facts = facts_in(state, value, state->cfg->predecessors[edge]);
    const guard_t *guard = &state->edge_guards[edge];
    return guard->present ? refine_by_guard(state, facts, value, guard) : facts;
}

anvil_int_facts_t anvil_opt_facts_on_edge(const anvil_value_facts_t *state, const anvil_value_t *value, const anvil_block_t *from, const anvil_block_t *to)
{
    size_t source = anvil_opt_cfg_index(state->cfg, from);
    size_t target = anvil_opt_cfg_index(state->cfg, to);
    if (source >= state->cfg->count || target >= state->cfg->count)
        return anvil_opt_facts_of(state, value);
    for (size_t edge = state->cfg->predecessor_offsets[target]; edge < state->cfg->predecessor_offsets[target + 1]; edge++)
        if (state->cfg->predecessors[edge] == source)
            return facts_on_edge(state, value, edge);
    return facts_in(state, value, source);
}

int anvil_opt_facts_decide(anvil_op_t op, anvil_int_facts_t left, anvil_int_facts_t right)
{
    if (is_empty(left) || is_empty(right))
        return -1;
    switch (op) {
    case ANVIL_OP_CMP_EQ:
    case ANVIL_OP_CMP_NE: {
        bool apart = (left.one & right.zero) || (left.zero & right.one) || left.umax < right.umin || right.umax < left.umin || left.smax < right.smin ||
                     right.smax < left.smin;
        if (apart)
            return op == ANVIL_OP_CMP_NE;
        if (left.umin == left.umax && right.umin == right.umax)
            return op == ANVIL_OP_CMP_EQ;
        return -1;
    }
    case ANVIL_OP_CMP_ULT:
        return left.umax < right.umin ? 1 : left.umin >= right.umax ? 0 : -1;
    case ANVIL_OP_CMP_ULE:
        return left.umax <= right.umin ? 1 : left.umin > right.umax ? 0 : -1;
    case ANVIL_OP_CMP_LT:
        return left.smax < right.smin ? 1 : left.smin >= right.smax ? 0 : -1;
    case ANVIL_OP_CMP_LE:
        return left.smax <= right.smin ? 1 : left.smin > right.smax ? 0 : -1;
    case ANVIL_OP_CMP_UGT:
    case ANVIL_OP_CMP_UGE:
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_GE:
        return anvil_opt_facts_decide(anvil_op_swapped_compare(op), right, left);
    default:
        return -1;
    }
}

/* The facts of integer operation `instr`'s result given its operands'
 * (`right` ignored for one operand): its bit rules and bound rules met. */
static anvil_int_facts_t facts_of_operation(const anvil_instr_t *instr, anvil_int_facts_t left, anvil_int_facts_t right);

/* The facts of a one- or two-operand integer operation `instr` from its
 * operands' facts where `block` runs, each refined by `condition` having
 * `outcome` when `condition` is not NULL. */
static anvil_int_facts_t operation_facts(const anvil_value_facts_t *state, const anvil_instr_t *instr, size_t block, const anvil_value_t *condition,
                                         bool outcome)
{
    if (!instr->num_operands || instr->num_operands > 2)
        return full_facts(anvil_opt_int_width(instr->result));
    anvil_int_facts_t operands[2];
    for (size_t operand = 0; operand < instr->num_operands; operand++) {
        const anvil_value_t *value = instr->operands[operand];
        if (!anvil_opt_int_width(value))
            return full_facts(anvil_opt_int_width(instr->result));
        operands[operand] = facts_in(state, value, block);
        if (condition)
            operands[operand] = refine(state, operands[operand], value, condition, outcome, 0);
    }
    anvil_int_facts_t right = instr->num_operands > 1 ? operands[1] : operands[0];
    if (is_empty(operands[0]) || is_empty(right))
        return empty_facts();
    return facts_of_operation(instr, operands[0], right);
}

/* A select's arm where the select takes it (`condition` has `outcome`):
 * the arm refined by the condition, and an operation the arm computes
 * evaluated on its operands so refined (`x < 0 ? -x : x` is not
 * negative when the negation cannot wrap). */
static anvil_int_facts_t arm_facts(const anvil_value_facts_t *state, const anvil_value_t *arm, const anvil_value_t *condition, bool outcome,
                                   size_t block)
{
    anvil_int_facts_t facts = refine(state, facts_in(state, arm, block), arm, condition, outcome, 0);
    const anvil_instr_t *def = arm->kind == ANVIL_VAL_INSTR ? arm->data.instr : NULL;
    unsigned width = anvil_opt_int_width(arm);
    if (!def || !width || is_empty(facts) || def->op == ANVIL_OP_PHI || def->op == ANVIL_OP_SELECT || def->op == ANVIL_OP_LOAD)
        return facts;
    anvil_int_facts_t computed = operation_facts(state, def, block, condition, outcome);
    return is_empty(computed) ? computed : meet_facts(facts, computed, width);
}

/* The facts of `instr`'s result from its operands' facts where `block`
 * runs; a PHI's operands are read on its edges. */
static anvil_int_facts_t evaluate(const anvil_value_facts_t *state, const anvil_instr_t *instr, size_t block)
{
    unsigned width = anvil_opt_int_width(instr->result);
    anvil_int_facts_t unknown = full_facts(width);
    if (instr->op == ANVIL_OP_PHI) {
        size_t home = state->block_of[anvil_def_use_definition(state->uses, instr->result)];
        const anvil_opt_cfg_t *cfg = state->cfg;
        for (size_t edge = cfg->predecessor_offsets[home]; edge < cfg->predecessor_offsets[home + 1]; edge++)
            state->edge_of_source[cfg->predecessors[edge]] = edge;
        anvil_int_facts_t result = empty_facts();
        for (size_t incoming = 0; incoming < instr->num_phi_incoming && incoming < instr->num_operands; incoming++) {
            size_t from = anvil_opt_cfg_index(cfg, instr->phi_blocks[incoming]);
            if (from >= cfg->count || cfg->idom[from] == SIZE_MAX)
                continue;
            size_t edge = state->edge_of_source[from];
            if (edge < cfg->predecessor_offsets[home] || edge >= cfg->predecessor_offsets[home + 1] || cfg->predecessors[edge] != from)
                return full_facts(width);
            result = join_facts(result, facts_on_edge(state, instr->operands[incoming], edge), width);
        }
        return result;
    }
    if (instr->op == ANVIL_OP_SELECT) {
        if (instr->num_operands != 3)
            return unknown;
        anvil_int_facts_t condition = facts_in(state, instr->operands[0], block);
        anvil_int_facts_t on_true = arm_facts(state, instr->operands[1], instr->operands[0], true, block);
        anvil_int_facts_t on_false = arm_facts(state, instr->operands[2], instr->operands[0], false, block);
        uint64_t chosen;
        if (is_empty(condition))
            return empty_facts();
        if (anvil_opt_facts_is_constant(condition, &chosen))
            return chosen ? on_true : on_false;
        return join_facts(on_true, on_false, width);
    }
    if (instr->op == ANVIL_OP_LOAD)
        return instr->num_operands ? table_facts(instr, width) : unknown;
    return operation_facts(state, instr, block, NULL, false);
}

/* Saturating sums: the exact bounds clamped to the type's range. */
static anvil_int_facts_t saturated_bounds(anvil_op_t op, anvil_int_facts_t a, anvil_int_facts_t b, unsigned width)
{
    anvil_int_facts_t result = full_facts(width);
    bool subtract = op == ANVIL_OP_SUB_SAT_U || op == ANVIL_OP_SUB_SAT_S;
    if (op == ANVIL_OP_ADD_SAT_U || op == ANVIL_OP_SUB_SAT_U) {
        uint64_t low, high;
        int low_out = unsigned_sum(a.umin, subtract ? b.umax : b.umin, width, subtract, &low);
        int high_out = unsigned_sum(a.umax, subtract ? b.umin : b.umax, width, subtract, &high);
        result.umin = low_out > 0 ? anvil_opt_width_mask(width) : low_out < 0 ? 0 : low;
        result.umax = high_out > 0 ? anvil_opt_width_mask(width) : high_out < 0 ? 0 : high;
        return result;
    }
    int64_t low, high;
    int low_out = signed_sum(a.smin, subtract ? b.smax : b.smin, width, subtract, &low);
    int high_out = signed_sum(a.smax, subtract ? b.smin : b.smax, width, subtract, &high);
    result.smin = low_out > 0 ? signed_highest(width) : low_out < 0 ? signed_lowest(width) : low;
    result.smax = high_out > 0 ? signed_highest(width) : high_out < 0 ? signed_lowest(width) : high;
    return result;
}

static anvil_int_facts_t facts_of_operation(const anvil_instr_t *instr, anvil_int_facts_t left, anvil_int_facts_t right)
{
    unsigned width = anvil_opt_int_width(instr->result);
    anvil_int_facts_t unknown = full_facts(width);
    if (!width || !instr->num_operands)
        return unknown;
    if (is_empty(left) || (instr->num_operands > 1 && is_empty(right)))
        return empty_facts();
    uint64_t mask = anvil_opt_width_mask(width);
    bool is_unsigned = !anvil_type_is_signed(instr->result->type);
    bool no_wrap = instr->no_wrap;
    anvil_int_facts_t bits = unknown;
    anvil_int_facts_t bounds = unknown;
    uint64_t count;
    int shift;
    switch (instr->op) {
    case ANVIL_OP_AND:
        bits.zero = left.zero | right.zero;
        bits.one = left.one & right.one;
        bounds.umax = umin_of(left.umax, right.umax);
        if (left.smin >= 0 || right.smin >= 0) {
            bounds.smin = 0;
            bounds.smax = left.smin >= 0 && right.smin >= 0 ? smin_of(left.smax, right.smax) : left.smin >= 0 ? left.smax : right.smax;
        }
        break;
    case ANVIL_OP_OR:
        bits.zero = left.zero & right.zero;
        bits.one = left.one | right.one;
        bounds.umin = umax_of(left.umin, right.umin);
        break;
    case ANVIL_OP_XOR:
        bits.zero = (left.zero & right.zero) | (left.one & right.one);
        bits.one = (left.zero & right.one) | (left.one & right.zero);
        break;
    case ANVIL_OP_NOT:
        bits.zero = left.one;
        bits.one = left.zero;
        bounds.umin = ~left.umax & mask;
        bounds.umax = ~left.umin & mask;
        bounds.smin = ~left.smax;
        bounds.smax = ~left.smin;
        break;
    case ANVIL_OP_ABS:
        /* A value with its sign bit clear is its own; otherwise the low
         * zeros and the lowest one survive negation.  A no-wrap ABS (its
         * operand never the most negative value) is never negative. */
        if (left.zero & anvil_opt_sign_bit(width)) {
            bits = left;
            bounds = left;
        } else {
            uint64_t low_zeros = left.zero & ~(left.zero + 1);
            bits.zero = low_zeros;
            bits.one = left.one & (low_zeros + 1);
        }
        if (no_wrap && !is_unsigned) {
            bits.zero |= anvil_opt_sign_bit(width);
            bounds.smin = bounds.smin > 0 ? bounds.smin : 0;
        }
        break;
    case ANVIL_OP_NEG:
        bits = sum_bits(anvil_opt_facts_constant(0, width), left, width, true);
        bounds = sum_bounds(anvil_opt_facts_constant(0, width), left, width, true, no_wrap && is_unsigned, no_wrap && !is_unsigned);
        break;
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
        bits = sum_bits(left, right, width, instr->op == ANVIL_OP_SUB);
        bounds = sum_bounds(left, right, width, instr->op == ANVIL_OP_SUB, no_wrap && is_unsigned, no_wrap && !is_unsigned);
        /* A no-wrap absolute value written out, as a no-wrap ABS. */
        if (no_wrap && !is_unsigned && anvil_opt_sign_mask_magnitude(instr)) {
            bits.zero |= anvil_opt_sign_bit(width);
            bounds.smin = bounds.smin > 0 ? bounds.smin : 0;
        }
        break;
    case ANVIL_OP_MUL: {
        bool square = instr->num_operands == 2 && instr->operands[0] == instr->operands[1];
        bits = product_bits(left, right, width, square);
        bounds = product_bounds(left, right, width, square, no_wrap && is_unsigned, no_wrap && !is_unsigned);
        break;
    }
    case ANVIL_OP_UMULH:
        bounds.umin = anvil_opt_mul_high(left.umin, right.umin, width, false);
        bounds.umax = anvil_opt_mul_high(left.umax, right.umax, width, false);
        break;
    case ANVIL_OP_UDIV:
    case ANVIL_OP_SDIV:
        bounds = quotient_bounds(instr->op, left, right, width);
        break;
    case ANVIL_OP_UMOD:
    case ANVIL_OP_SMOD:
        bounds = remainder_bounds(instr->op, left, right, width);
        if (instr->op == ANVIL_OP_UMOD && anvil_opt_facts_is_constant(right, &count) && anvil_opt_power_of_two_bits(count, &shift)) {
            bits.zero = left.zero | (mask & ~(count - 1));
            bits.one = left.one & (count - 1);
        }
        break;
    case ANVIL_OP_ADD_SAT_U:
    case ANVIL_OP_ADD_SAT_S:
    case ANVIL_OP_SUB_SAT_U:
    case ANVIL_OP_SUB_SAT_S:
        bounds = saturated_bounds(instr->op, left, right, width);
        break;
    case ANVIL_OP_SHL:
    case ANVIL_OP_SHR:
    case ANVIL_OP_SAR:
        if (anvil_opt_facts_is_constant(right, &count) && count < width)
            bits = shift_bits(instr->op, left, (unsigned)count, width);
        bounds = shift_bounds(instr->op, left, right, width);
        break;
    case ANVIL_OP_CTPOP:
    case ANVIL_OP_CTLZ:
    case ANVIL_OP_CTTZ:
    case ANVIL_OP_BSWAP:
        bits = bit_operation_facts(instr->op, left, width);
        break;
    case ANVIL_OP_TRUNC: {
        unsigned source = anvil_opt_int_width(instr->operands[0]);
        bits.zero = left.zero & mask;
        bits.one = left.one & mask;
        if (left.umax <= mask) {
            bounds.umin = left.umin;
            bounds.umax = left.umax;
        } else if (left.umax - left.umin <= mask && (left.umin & mask) <= (left.umax & mask)) {
            bounds.umin = left.umin & mask;
            bounds.umax = left.umax & mask;
        }
        if (left.smin >= signed_lowest(width) && left.smax <= signed_highest(width)) {
            bounds.smin = left.smin;
            bounds.smax = left.smax;
        }
        /* Exact: the source is the result extended by its signedness. */
        if (no_wrap && source > width && is_unsigned && left.umin <= mask) {
            bounds.umin = umax_of(bounds.umin, left.umin);
            bounds.umax = umin_of(bounds.umax, left.umax);
        } else if (no_wrap && source > width && !is_unsigned && left.smax >= signed_lowest(width) && left.smin <= signed_highest(width)) {
            bounds.smin = smax_of(bounds.smin, left.smin);
            bounds.smax = smin_of(bounds.smax, left.smax);
        }
        break;
    }
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_SEXT: {
        unsigned source = anvil_opt_int_width(instr->operands[0]);
        uint64_t upper = mask & ~anvil_opt_width_mask(source);
        uint64_t sign = anvil_opt_sign_bit(source);
        bits.zero = left.zero;
        bits.one = left.one;
        if (instr->op == ANVIL_OP_ZEXT || (left.zero & sign))
            bits.zero |= upper;
        else if (left.one & sign)
            bits.one |= upper;
        if (instr->op == ANVIL_OP_ZEXT) {
            bounds.umin = left.umin;
            bounds.umax = left.umax;
        } else {
            bounds.smin = left.smin;
            bounds.smax = left.smax;
        }
        break;
    }
    case ANVIL_OP_BITCAST:
        if (anvil_opt_int_width(instr->operands[0]) == width)
            return left;
        break;
    case ANVIL_OP_CMP_EQ:
    case ANVIL_OP_CMP_NE:
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_LE:
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_GE:
    case ANVIL_OP_CMP_ULT:
    case ANVIL_OP_CMP_ULE:
    case ANVIL_OP_CMP_UGT:
    case ANVIL_OP_CMP_UGE: {
        if (instr->num_operands != 2)
            break;
        anvil_int_facts_t zero = anvil_opt_facts_constant(0, 1);
        int decided = instr->operands[0] == instr->operands[1] ? anvil_opt_facts_decide(instr->op, zero, zero) : anvil_opt_facts_decide(instr->op, left, right);
        return decided < 0 ? unknown : anvil_opt_facts_constant((uint64_t)decided, 1);
    }
    default:
        return unknown;
    }
    return meet_facts(reconcile(bits, width), reconcile(bounds, width), width);
}

bool anvil_opt_facts_exact(anvil_op_t op, anvil_int_facts_t left, anvil_int_facts_t right, unsigned width, bool is_unsigned)
{
    if (!width || is_empty(left) || is_empty(right))
        return false;
    bool subtract = op == ANVIL_OP_SUB;
    if (op == ANVIL_OP_ADD || op == ANVIL_OP_SUB) {
        if (is_unsigned) {
            uint64_t low, high;
            return !unsigned_sum(left.umin, subtract ? right.umax : right.umin, width, subtract, &low) &&
                   !unsigned_sum(left.umax, subtract ? right.umin : right.umax, width, subtract, &high);
        }
        int64_t low, high;
        return !signed_sum(left.smin, subtract ? right.smax : right.smin, width, subtract, &low) &&
               !signed_sum(left.smax, subtract ? right.smin : right.smax, width, subtract, &high);
    }
    if (op != ANVIL_OP_MUL)
        return false;
    if (is_unsigned) {
        uint64_t product;
        return unsigned_product(left.umax, right.umax, width, &product);
    }
    int64_t corner;
    return !signed_product(left.smin, right.smin, width, &corner) && !signed_product(left.smin, right.smax, width, &corner) &&
           !signed_product(left.smax, right.smin, width, &corner) && !signed_product(left.smax, right.smax, width, &corner);
}

anvil_int_facts_t anvil_opt_facts_evaluate_at(const anvil_value_facts_t *state, const anvil_instr_t *instr, const anvil_block_t *block)
{
    size_t index = anvil_opt_cfg_index(state->cfg, block);
    if (!instr->result || !anvil_opt_int_width(instr->result) || index >= state->cfg->count)
        return full_facts(anvil_opt_int_width(instr->result));
    anvil_int_facts_t own = facts_in(state, instr->result, index);
    if (instr->op == ANVIL_OP_PHI)
        return own;
    return meet_facts(own, evaluate(state, instr, index), anvil_opt_int_width(instr->result));
}

/* The guard of `block`: its only predecessor it does not dominate (the
 * others reach it through it, by back edges) ends in a branch with one
 * edge into it. */
static void find_guard(anvil_value_facts_t *state, size_t block)
{
    const anvil_opt_cfg_t *cfg = state->cfg;
    size_t outside = SIZE_MAX;
    size_t count = 0;
    if (block == cfg->entry || cfg->idom[block] == SIZE_MAX)
        return;
    for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++) {
        size_t from = cfg->predecessors[edge];
        if (cfg->idom[from] == SIZE_MAX || dominates(state, block, from))
            continue;
        count++;
        outside = edge;
    }
    if (count == 1)
        state->guards[block] = state->edge_guards[outside];
}

/* The guard of every predecessor edge: a two-way branch's condition and
 * outcome, or, for a switch's only edge into a block, the selector equal
 * to that case's value or (the default edge) none of the cases.  A
 * switch's edges are counted per target once (`counts` and `cases`, by
 * block, are scratch). */
static void find_edge_guards(anvil_value_facts_t *state, size_t *counts, const anvil_value_t **cases)
{
    const anvil_opt_cfg_t *cfg = state->cfg;
    for (size_t source = 0; source < cfg->count; source++) {
        const anvil_instr_t *term = cfg->blocks[source]->last;
        bool is_switch = term && term->op == ANVIL_OP_SWITCH && term->num_operands;
        if (is_switch) {
            for (size_t edge = cfg->successor_offsets[source]; edge < cfg->successor_offsets[source + 1]; edge++)
                counts[cfg->successors[edge]] = 0;
            for (size_t index = 0; index <= term->num_switch_cases; index++) {
                size_t target = anvil_opt_cfg_index(cfg, index ? term->switch_blocks[index - 1] : term->true_block);
                if (target >= cfg->count)
                    continue;
                counts[target]++;
                if (index)
                    cases[target] = term->operands[index];
            }
        }
        for (size_t successor = cfg->successor_offsets[source]; successor < cfg->successor_offsets[source + 1]; successor++) {
            size_t target = cfg->successors[successor];
            for (size_t edge = cfg->predecessor_offsets[target]; edge < cfg->predecessor_offsets[target + 1]; edge++) {
                if (cfg->predecessors[edge] != source)
                    continue;
                guard_t *guard = &state->edge_guards[edge];
                int outcome = anvil_opt_branch_outcome(cfg->blocks[source], cfg->blocks[target]);
                if (outcome >= 0)
                    *guard = (guard_t){ .condition = term->operands[0], .outcome = outcome == 1, .present = true };
                else if (is_switch && counts[target] == 1 && cfg->blocks[target] == term->true_block)
                    *guard = (guard_t){ .condition = term->operands[0], .default_of = term, .present = true };
                else if (is_switch && counts[target] == 1)
                    *guard = (guard_t){ .condition = term->operands[0], .case_value = cases[target], .present = true };
            }
        }
    }
}

/* Counts (cursor NULL) or records a value a guard of `block` constrains. */
static void add_record(anvil_value_facts_t *state, const anvil_value_t *value, size_t block, size_t *cursor)
{
    size_t key = key_of(state, value);
    if (key == SIZE_MAX)
        return;
    if (cursor)
        state->records[cursor[key]++] = block;
    else
        state->record_offsets[key + 1]++;
}

/* A compared value and those through_chain reaches from it. */
static void add_chain(anvil_value_facts_t *state, const anvil_value_t *value, size_t block, size_t *cursor, unsigned depth)
{
    add_record(state, value, block, cursor);
    if (depth >= CHAIN_DEPTH || value->kind != ANVIL_VAL_INSTR)
        return;
    const anvil_instr_t *instr = value->data.instr;
    if (instr->op == ANVIL_OP_ZEXT || instr->op == ANVIL_OP_SEXT)
        add_chain(state, instr->operands[0], block, cursor, depth + 1);
    else if ((instr->op == ANVIL_OP_ADD || instr->op == ANVIL_OP_SUB || instr->op == ANVIL_OP_AND) && instr->num_operands == 2)
        for (size_t side = 0; side < 2; side++)
            if (instr->operands[1 - side]->kind == ANVIL_VAL_CONST_INT)
                add_chain(state, instr->operands[side], block, cursor, depth + 1);
}

static void add_condition(anvil_value_facts_t *state, const anvil_value_t *condition, size_t block, size_t *cursor, unsigned depth)
{
    add_record(state, condition, block, cursor);
    if (depth >= REFINE_DEPTH || condition->kind != ANVIL_VAL_INSTR || condition->type->kind != ANVIL_TYPE_I1)
        return;
    const anvil_instr_t *instr = condition->data.instr;
    if (instr->op == ANVIL_OP_AND || instr->op == ANVIL_OP_OR || instr->op == ANVIL_OP_XOR || instr->op == ANVIL_OP_NOT)
        for (size_t operand = 0; operand < instr->num_operands; operand++)
            add_condition(state, instr->operands[operand], block, cursor, depth + 1);
    else if (anvil_op_is_compare(instr->op) && instr->num_operands == 2)
        for (size_t operand = 0; operand < 2; operand++)
            add_chain(state, instr->operands[operand], block, cursor, 0);
}

/* In dominator-tree preorder (`preorder`), so each value's records are. */
static void add_guard_records(anvil_value_facts_t *state, const size_t *preorder, size_t *cursor)
{
    for (size_t position = 0; position < state->cfg->reachable_count; position++) {
        size_t block = preorder[position];
        const guard_t *guard = &state->guards[block];
        if (!guard->present)
            continue;
        if (guard->default_of)
            add_record(state, guard->condition, block, cursor);
        else if (guard->case_value)
            add_chain(state, guard->condition, block, cursor, 0);
        else
            add_condition(state, guard->condition, block, cursor, 0);
    }
}

/* Each record's parent: the nearest earlier record of its value whose block
 * dominates its own (`stack`, as long as the records, is scratch). */
static void link_records(anvil_value_facts_t *state, size_t *stack)
{
    for (size_t key = 0; key < state->keys; key++) {
        size_t depth = 0;
        for (size_t record = state->record_offsets[key]; record < state->record_offsets[key + 1]; record++) {
            while (depth && !dominates(state, state->records[stack[depth - 1]], state->records[record]))
                depth--;
            state->record_parents[record] = depth ? stack[depth - 1] : SIZE_MAX;
            stack[depth++] = record;
        }
    }
}

/* Marks the readers of instruction `index`'s result for the next sweep
 * that visits them. */
static void mark_readers(const anvil_def_use_t *uses, size_t index, unsigned char *dirty)
{
    for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++)
        dirty[uses->users[use]] = 1;
}

/* Optimistic sweeps in reverse postorder, every value starting unreached:
 * joins until nothing changes (PHIs widening), then narrowing sweeps.
 * After the first sweep, one visits only the values whose operands
 * changed since they were last evaluated; when those settle, a full sweep
 * checks every value (a guard's operands change the facts of the values
 * it guards, which read no such operand), sparse sweeps following again
 * while it changes any.  Narrowing recomputes the values widening or giving
 * up forced, then what the values it tightens feed (in a later sweep for
 * a reader before them). */
static bool solve(anvil_ctx_t *ctx, anvil_value_facts_t *state)
{
    const anvil_def_use_t *uses = state->uses;
    const anvil_opt_cfg_t *cfg = state->cfg;
    size_t count = uses->count ? uses->count : 1;
    unsigned char *changes = anvil_ctx_calloc(ctx, count, sizeof(*changes));
    unsigned char *dirty = anvil_ctx_calloc(ctx, count, sizeof(*dirty));
    unsigned char *widths = anvil_ctx_calloc(ctx, count, sizeof(*widths)); /* 0: not solved (not an integer, or outside the slice) */
    unsigned char *forced = anvil_ctx_calloc(ctx, count, sizeof(*forced));
    if (!changes || !dirty || !widths || !forced) {
        free(changes);
        free(dirty);
        free(widths);
        free(forced);
        return false;
    }
    for (size_t index = 0; index < uses->count; index++) {
        unsigned width = anvil_opt_int_width(uses->instructions[index]->result);
        widths[index] = (unsigned char)(state->solved && !state->solved[index] ? 0 : width);
        state->facts[index] = widths[index] ? empty_facts() : full_facts(width);
    }
    bool cyclic = anvil_opt_cfg_has_cycle(cfg), widened = false, sparse = false;
    for (unsigned round = 0;; round++) {
        bool changed = false;
        for (size_t rank = 0; rank < cfg->reachable_count; rank++) {
            size_t block = cfg->rpo[rank];
            for (size_t index = state->block_first[block]; index < state->block_end[block]; index++) {
                const anvil_instr_t *instr = uses->instructions[index];
                unsigned width = widths[index];
                if (!width || (sparse && !dirty[index]))
                    continue;
                dirty[index] = 0;
                anvil_int_facts_t previous = state->facts[index];
                anvil_int_facts_t next = join_facts(previous, evaluate(state, instr, block), width);
                if (same_facts(previous, next))
                    continue;
                if (instr->op == ANVIL_OP_PHI && !is_empty(previous)) {
                    if (changes[index] < GIVE_UP_AFTER)
                        changes[index]++;
                    forced[index] |= changes[index] >= WIDEN_AFTER || round >= ROUND_LIMIT;
                    if (changes[index] >= GIVE_UP_AFTER || round >= ROUND_LIMIT)
                        next = full_facts(width);
                    else if (changes[index] >= WIDEN_AFTER)
                        next = widen(previous, next, width);
                }
                forced[index] |= round >= SETTLE_LIMIT;
                widened |= forced[index];
                if (round >= SETTLE_LIMIT)
                    next = full_facts(width);
                if (!same_facts(previous, next)) {
                    state->facts[index] = next;
                    mark_readers(uses, index, dirty);
                    changed = true;
                }
            }
        }
        if (!cyclic || (!changed && !sparse))
            break;
        sparse = changed;
    }
    memset(dirty, 0, count * sizeof(*dirty));
    for (unsigned round = 0; widened && round < NARROW_ROUNDS; round++) {
        for (size_t rank = 0; rank < cfg->reachable_count; rank++) {
            size_t block = cfg->rpo[rank];
            for (size_t index = state->block_first[block]; index < state->block_end[block]; index++) {
                unsigned width = widths[index];
                if (!width || (!dirty[index] && !forced[index]))
                    continue;
                dirty[index] = 0;
                forced[index] = 0;
                anvil_int_facts_t previous = state->facts[index];
                state->facts[index] = meet_facts(previous, evaluate(state, uses->instructions[index], block), width);
                if (!same_facts(previous, state->facts[index]))
                    mark_readers(uses, index, dirty);
            }
        }
    }
    free(changes);
    free(dirty);
    free(widths);
    free(forced);
    return true;
}

void anvil_opt_value_facts_destroy(anvil_value_facts_t *state)
{
    if (!state)
        return;
    free(state->facts);
    free(state->block_of);
    free(state->block_first);
    free(state->block_end);
    anvil_dominator_tree_destroy(&state->tree);
    free(state->guards);
    free(state->edge_guards);
    free(state->edge_of_source);
    free(state->record_offsets);
    free(state->records);
    free(state->record_parents);
    free(state->solved);
    free(state);
}

/* Pushes `value`'s key on `stack` unless it was seen. */
static void want_value(const anvil_value_facts_t *state, const anvil_value_t *value, unsigned char *seen, size_t *stack, size_t *depth)
{
    size_t key = value ? key_of(state, value) : SIZE_MAX;
    if (key != SIZE_MAX && !seen[key]) {
        seen[key] = 1;
        stack[(*depth)++] = key;
    }
}

/* Marks state->solved with the instructions the facts of `queries` read:
 * their operands, the conditions of the guards refining them and of the
 * edges into a PHI's block, and so on.  False only on allocation
 * failure. */
static bool want_slice(anvil_ctx_t *ctx, anvil_value_facts_t *state, const anvil_value_t *const *queries, size_t count)
{
    const anvil_def_use_t *uses = state->uses;
    const anvil_opt_cfg_t *cfg = state->cfg;
    unsigned char *seen = anvil_ctx_calloc(ctx, state->keys ? state->keys : 1, sizeof(*seen));
    size_t *stack = anvil_ctx_calloc(ctx, state->keys ? state->keys : 1, sizeof(*stack));
    state->solved = anvil_ctx_calloc(ctx, uses->count ? uses->count : 1, sizeof(*state->solved));
    if (!seen || !stack || !state->solved) {
        free(seen);
        free(stack);
        return false;
    }
    size_t depth = 0;
    for (size_t query = 0; query < count; query++)
        want_value(state, queries[query], seen, stack, &depth);
    while (depth) {
        size_t key = stack[--depth];
        for (size_t record = state->record_offsets[key]; record < state->record_offsets[key + 1]; record++)
            want_value(state, state->guards[state->records[record]].condition, seen, stack, &depth);
        if (key >= uses->count)
            continue;
        const anvil_instr_t *instr = uses->instructions[key];
        state->solved[key] = 1;
        for (size_t operand = 0; operand < instr->num_operands; operand++)
            want_value(state, instr->operands[operand], seen, stack, &depth);
        size_t home = state->block_of[key];
        if (instr->op != ANVIL_OP_PHI || home >= cfg->count)
            continue;
        for (size_t edge = cfg->predecessor_offsets[home]; edge < cfg->predecessor_offsets[home + 1]; edge++)
            if (state->edge_guards[edge].present)
                want_value(state, state->edge_guards[edge].condition, seen, stack, &depth);
    }
    free(seen);
    free(stack);
    return true;
}

static anvil_value_facts_t *value_facts(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_opt_cfg_t *cfg, const anvil_value_t *const *queries,
                                        size_t queried)
{
    if (!func || !func->parent || !uses || !cfg || !cfg->count)
        return NULL;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_value_facts_t *state = anvil_ctx_calloc(ctx, 1, sizeof(*state));
    if (!state)
        return NULL;
    state->func = func;
    state->uses = uses;
    state->cfg = cfg;
    state->keys = uses->count + func->num_params;
    size_t count = uses->count ? uses->count : 1;
    state->facts = anvil_ctx_calloc(ctx, count, sizeof(*state->facts));
    state->block_of = anvil_ctx_calloc(ctx, count, sizeof(*state->block_of));
    state->block_first = anvil_ctx_calloc(ctx, cfg->count, sizeof(*state->block_first));
    state->block_end = anvil_ctx_calloc(ctx, cfg->count, sizeof(*state->block_end));
    size_t edges = cfg->predecessor_offsets[cfg->count];
    state->guards = anvil_ctx_calloc(ctx, cfg->count, sizeof(*state->guards));
    state->edge_guards = anvil_ctx_calloc(ctx, edges ? edges : 1, sizeof(*state->edge_guards));
    state->edge_of_source = anvil_ctx_calloc(ctx, cfg->count, sizeof(*state->edge_of_source));
    state->record_offsets = anvil_ctx_calloc(ctx, state->keys + 1, sizeof(*state->record_offsets));
    size_t *scratch = anvil_ctx_calloc(ctx, cfg->count, sizeof(*scratch));
    const anvil_value_t **cases = anvil_ctx_calloc(ctx, cfg->count, sizeof(*cases));
    if (!state->facts || !state->block_of || !state->block_first || !state->block_end || !state->guards || !state->edge_guards ||
        !state->edge_of_source || !state->record_offsets || !scratch || !cases || !anvil_dominator_tree_build(cfg, &state->tree)) {
        free(scratch);
        free(cases);
        anvil_opt_value_facts_destroy(state);
        return NULL;
    }
    find_edge_guards(state, scratch, cases);
    free(cases);
    for (size_t block = 0; block < cfg->count; block++)
        if (state->tree.enter[block] != SIZE_MAX)
            scratch[state->tree.enter[block]] = block;
    for (size_t index = 0; index < uses->count; index++) {
        const anvil_instr_t *instr = uses->instructions[index];
        size_t block = anvil_opt_cfg_index(cfg, instr->parent);
        state->block_of[index] = block;
        if (block >= cfg->count)
            continue;
        if (instr == instr->parent->first)
            state->block_first[block] = index;
        state->block_end[block] = index + 1;
    }
    for (size_t block = 0; block < cfg->count; block++)
        find_guard(state, block);
    add_guard_records(state, scratch, NULL);
    for (size_t key = 0; key < state->keys; key++)
        state->record_offsets[key + 1] += state->record_offsets[key];
    size_t total = state->record_offsets[state->keys];
    state->records = anvil_ctx_calloc(ctx, total ? total : 1, sizeof(*state->records));
    state->record_parents = anvil_ctx_calloc(ctx, total ? total : 1, sizeof(*state->record_parents));
    size_t *cursor = anvil_ctx_calloc(ctx, total > state->keys ? total : state->keys ? state->keys : 1, sizeof(*cursor));
    if (!state->records || !state->record_parents || !cursor) {
        free(cursor);
        free(scratch);
        anvil_opt_value_facts_destroy(state);
        return NULL;
    }
    memcpy(cursor, state->record_offsets, state->keys * sizeof(*cursor));
    add_guard_records(state, scratch, cursor);
    free(scratch);
    link_records(state, cursor);
    free(cursor);
    if ((queries && !want_slice(ctx, state, queries, queried)) || !solve(ctx, state)) {
        anvil_opt_value_facts_destroy(state);
        return NULL;
    }
    return state;
}

anvil_value_facts_t *anvil_opt_value_facts(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_opt_cfg_t *cfg)
{
    return value_facts(func, uses, cfg, NULL, 0);
}

anvil_value_facts_t *anvil_opt_value_facts_for(anvil_func_t *func, const anvil_def_use_t *uses, const anvil_opt_cfg_t *cfg, const anvil_value_t *const *queries,
                                               size_t count)
{
    return value_facts(func, uses, cfg, queries, count);
}
