/*
 * ANVIL - Constant Folding Pass
 * 
 * Evaluates constant expressions at compile time.
 * Examples:
 *   - add 3, 5 -> 8
 *   - mul x, 0 -> 0
 *   - add x, 0 -> x
 *   - mul x, 1 -> x
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "anvil/anvil_analysis.h"
#include <limits.h>
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Remove a folded instruction after its result has been replaced. */
static void mark_dead(anvil_instr_t *instr)
{
    anvil_opt_erase_instr(instr);
}

static unsigned type_int_bits(const anvil_type_t *type)
{
    if (!type) return 64;

    switch (type->kind) {
        case ANVIL_TYPE_I1:
            return 1;
        case ANVIL_TYPE_I8:
        case ANVIL_TYPE_U8:
            return 8;
        case ANVIL_TYPE_I16:
        case ANVIL_TYPE_U16:
            return 16;
        case ANVIL_TYPE_I32:
        case ANVIL_TYPE_U32:
            return 32;
        case ANVIL_TYPE_I64:
        case ANVIL_TYPE_U64:
            return 64;
        default:
            break;
    }

    size_t size = anvil_type_size((anvil_type_t *)type);
    if (size == 0) return 64;
    if (size > SIZE_MAX / 8) return 64;

    size_t bits = size * 8;
    if (bits == 0) return 64;
    if (bits > 64) return 64;
    return (unsigned)bits;
}

static bool valid_shift_amount(int64_t amount, unsigned bits)
{
    return amount >= 0 && (uint64_t)amount < bits;
}

static anvil_value_t *fold_shift(anvil_ctx_t *ctx, anvil_op_t op,
                                 int64_t lhs, int64_t rhs,
                                 anvil_type_t *type)
{
    unsigned bits = type_int_bits(type);
    if (!valid_shift_amount(rhs, bits)) return NULL;

    unsigned amount = (unsigned)rhs;
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t value = ((uint64_t)lhs) & mask;
    uint64_t result;

    switch (op) {
        case ANVIL_OP_SHL:
            result = (value << amount) & mask;
            break;
        case ANVIL_OP_SHR:
            result = value >> amount;
            break;
        case ANVIL_OP_SAR:
            result = value >> amount;
            if (amount > 0 && (value & anvil_opt_sign_bit(bits))) {
                result |= mask ^ (mask >> amount);
            }
            result &= mask;
            break;
        default:
            return NULL;
    }

    return anvil_opt_make_const_int(ctx, type, (int64_t)result);
}

/* Try to fold a binary integer operation */
static anvil_value_t *try_fold_binop_int(anvil_ctx_t *ctx, anvil_op_t op,
                                          anvil_value_t *lhs, anvil_value_t *rhs,
                                          anvil_type_t *type)
{
    /* Both operands must be constants for full folding */
    if (anvil_opt_is_const_int(lhs) && anvil_opt_is_const_int(rhs)) {
        int64_t a = anvil_opt_get_const_int(lhs);
        int64_t b = anvil_opt_get_const_int(rhs);
        int64_t result;
        unsigned bits = type_int_bits(type);
        uint64_t mask = anvil_opt_width_mask(bits);
        int64_t smin, smax;
        anvil_opt_int_limits(bits, false, &smin, &smax);
        
        switch (op) {
            case ANVIL_OP_ADD:
                result = (int64_t)((((uint64_t)a) + ((uint64_t)b)) & mask);
                break;
            case ANVIL_OP_SUB:
                result = (int64_t)((((uint64_t)a) - ((uint64_t)b)) & mask);
                break;
            case ANVIL_OP_MUL:
                result = (int64_t)((((uint64_t)a) * ((uint64_t)b)) & mask);
                break;
            case ANVIL_OP_UMULH:
            case ANVIL_OP_SMULH:
                result = (int64_t)anvil_opt_mul_high((uint64_t)a, (uint64_t)b, bits, op == ANVIL_OP_SMULH);
                break;
            case ANVIL_OP_SDIV:
                a = anvil_opt_sign_extend((uint64_t)a, bits);
                b = anvil_opt_sign_extend((uint64_t)b, bits);
                if (b == 0 || (a == smin && b == -1)) return NULL;
                result = a / b;
                break;
            case ANVIL_OP_UDIV:
                if ((((uint64_t)b) & mask) == 0) return NULL;
                result = (int64_t)((((uint64_t)a) & mask) / (((uint64_t)b) & mask));
                break;
            case ANVIL_OP_SMOD:
                a = anvil_opt_sign_extend((uint64_t)a, bits);
                b = anvil_opt_sign_extend((uint64_t)b, bits);
                if (b == 0 || (a == smin && b == -1)) return NULL;
                result = a % b;
                break;
            case ANVIL_OP_UMOD:
                if ((((uint64_t)b) & mask) == 0) return NULL;
                result = (int64_t)((((uint64_t)a) & mask) % (((uint64_t)b) & mask));
                break;
            case ANVIL_OP_AND:  result = a & b; break;
            case ANVIL_OP_OR:   result = a | b; break;
            case ANVIL_OP_XOR:  result = a ^ b; break;
            case ANVIL_OP_SHL:
            case ANVIL_OP_SHR:
            case ANVIL_OP_SAR:
                return fold_shift(ctx, op, a, b, type);
            case ANVIL_OP_ROTL: {
                unsigned amount = (unsigned)((uint64_t)b % bits);
                uint64_t value = (uint64_t)a & mask;
                result = (int64_t)((amount ? (value << amount) | (value >> (bits - amount)) : value) & mask);
                break;
            }
            case ANVIL_OP_SMIN:
            case ANVIL_OP_SMAX: {
                int64_t left = anvil_opt_sign_extend((uint64_t)a, bits), right = anvil_opt_sign_extend((uint64_t)b, bits);
                result = (op == ANVIL_OP_SMIN) == (left < right) ? a : b;
                break;
            }
            case ANVIL_OP_UMIN:
            case ANVIL_OP_UMAX:
                result = (op == ANVIL_OP_UMIN) == (((uint64_t)a & mask) < ((uint64_t)b & mask)) ? a : b;
                break;
            default: return NULL;
        }
        
        return anvil_opt_make_const_int(ctx, type, result);
    }
    
    /* x op identity, and identity op x where the operation commutes. */
    int64_t identity;
    if (anvil_opt_right_identity(op, &identity) && anvil_opt_is_identity_constant(rhs, identity))
        return lhs;
    if (anvil_opt_integer_identity(op, &identity) && anvil_opt_is_identity_constant(lhs, identity))
        return rhs;
    switch (op) {
        case ANVIL_OP_SUB:
            /* x - x = 0 */
            if (lhs == rhs) return anvil_opt_make_const_int(ctx, type, 0);
            break;

        case ANVIL_OP_MUL:
            /* x * 0 = 0 */
            if (anvil_opt_is_zero(lhs) || anvil_opt_is_zero(rhs)) return anvil_opt_make_const_int(ctx, type, 0);
            break;

        case ANVIL_OP_SDIV:
        case ANVIL_OP_UDIV:
            /* 0 / x is only safe when x is known non-zero. */
            if (anvil_opt_is_zero(lhs) && anvil_opt_is_const_int(rhs) && anvil_opt_get_const_int(rhs) != 0)
                return anvil_opt_make_const_int(ctx, type, 0);
            break;

        case ANVIL_OP_SMOD:
        case ANVIL_OP_UMOD:
            /* x % 1 = 0 */
            if (anvil_opt_is_one(rhs)) return anvil_opt_make_const_int(ctx, type, 0);
            /* 0 % x is only safe when x is known non-zero. */
            if (anvil_opt_is_zero(lhs) && anvil_opt_is_const_int(rhs) && anvil_opt_get_const_int(rhs) != 0)
                return anvil_opt_make_const_int(ctx, type, 0);
            break;

        case ANVIL_OP_AND:
            /* x & 0 = 0 */
            if (anvil_opt_is_zero(lhs) || anvil_opt_is_zero(rhs)) return anvil_opt_make_const_int(ctx, type, 0);
            /* x & x = x */
            if (lhs == rhs) return lhs;
            break;

        case ANVIL_OP_OR:
            /* x | -1 = -1 */
            if (anvil_opt_is_all_ones(rhs)) return rhs;
            if (anvil_opt_is_all_ones(lhs)) return lhs;
            /* x | x = x */
            if (lhs == rhs) return lhs;
            break;

        case ANVIL_OP_XOR:
            /* x ^ x = 0 */
            if (lhs == rhs) return anvil_opt_make_const_int(ctx, type, 0);
            break;

        case ANVIL_OP_SHL:
        case ANVIL_OP_SHR:
        case ANVIL_OP_SAR:
            /* 0 << x = 0, 0 >> x = 0 only if the shift amount is valid. */
            if (anvil_opt_is_zero(lhs) && anvil_opt_is_const_int(rhs) &&
                valid_shift_amount(anvil_opt_get_const_int(rhs), type_int_bits(type))) {
                return anvil_opt_make_const_int(ctx, type, 0);
            }
            break;

        default:
            break;
    }

    return NULL;
}

/* Try to fold a binary float operation */
static anvil_value_t *try_fold_binop_float(anvil_ctx_t *ctx, anvil_op_t op,
                                            anvil_value_t *lhs, anvil_value_t *rhs,
                                            anvil_type_t *type)
{
    (void)ctx;
    (void)op;
    (void)lhs;
    (void)rhs;
    (void)type;

    /* The IR currently has strict FP semantics and no fast-math/no-sNaN or
     * exception flags. Host evaluation would erase target exceptions, compute
     * f32 through double (which can double-round), and is not an evaluator for
     * IBM HFP. Even x*1 and x/1 can observably quiet an sNaN. Leave all binary
     * FP operations intact until the target-format evaluator and formal flags
     * exist. */
    return NULL;
}

/* Try to fold comparison operations */
static anvil_value_t *try_fold_cmp(anvil_ctx_t *ctx, anvil_op_t op,
                                    anvil_value_t *lhs, anvil_value_t *rhs)
{
    if ((op == ANVIL_OP_CMP_NE && anvil_opt_is_zero(rhs)) || (op == ANVIL_OP_CMP_EQ && anvil_opt_is_one(rhs)))
    {
        if (lhs->kind == ANVIL_VAL_INSTR && lhs->data.instr->op == ANVIL_OP_ZEXT &&
            lhs->data.instr->operands[0]->type->kind == ANVIL_TYPE_I1)
            return lhs->data.instr->operands[0];
    }

    /* x cmp x */
    if (lhs == rhs && anvil_op_is_compare(op))
        return anvil_const_i1(ctx, anvil_op_holds_for_equal(op));
    
    /* Constant comparison */
    if (anvil_opt_is_const_int(lhs) && anvil_opt_is_const_int(rhs)) {
        int64_t a = anvil_opt_get_const_int(lhs);
        int64_t b = anvil_opt_get_const_int(rhs);
        uint64_t ua = (uint64_t)a;
        uint64_t ub = (uint64_t)b;
        bool result;
        
        switch (op) {
            case ANVIL_OP_CMP_EQ:  result = (a == b); break;
            case ANVIL_OP_CMP_NE:  result = (a != b); break;
            case ANVIL_OP_CMP_LT:  result = (a < b); break;
            case ANVIL_OP_CMP_LE:  result = (a <= b); break;
            case ANVIL_OP_CMP_GT:  result = (a > b); break;
            case ANVIL_OP_CMP_GE:  result = (a >= b); break;
            case ANVIL_OP_CMP_ULT: result = (ua < ub); break;
            case ANVIL_OP_CMP_ULE: result = (ua <= ub); break;
            case ANVIL_OP_CMP_UGT: result = (ua > ub); break;
            case ANVIL_OP_CMP_UGE: result = (ua >= ub); break;
            default: return NULL;
        }
        
        return anvil_const_i1(ctx, result);
    }
    
    return NULL;
}

static anvil_value_t *try_fold_fcmp(anvil_ctx_t *ctx,
                                     anvil_fcmp_pred_t predicate,
                                     anvil_value_t *lhs,
                                     anvil_value_t *rhs)
{
    /* Two constants rounded into hexadecimal floating point may become
     * one value, or order otherwise than the host's doubles. */
    if (!anvil_opt_is_const_float(lhs) || !anvil_opt_is_const_float(rhs) || !anvil_fp_format_is_ieee(anvil_ctx_get_fp_format(ctx)))
        return NULL;

    double a = anvil_opt_get_const_float(lhs);
    double b = anvil_opt_get_const_float(rhs);
    bool unordered = isnan(a) || isnan(b);
    bool ordered = !unordered;
    bool result;

    switch (predicate) {
        case ANVIL_FCMP_FALSE: result = false; break;
        case ANVIL_FCMP_OEQ: result = ordered && a == b; break;
        case ANVIL_FCMP_OGT: result = ordered && a > b; break;
        case ANVIL_FCMP_OGE: result = ordered && a >= b; break;
        case ANVIL_FCMP_OLT: result = ordered && a < b; break;
        case ANVIL_FCMP_OLE: result = ordered && a <= b; break;
        case ANVIL_FCMP_ONE: result = ordered && a != b; break;
        case ANVIL_FCMP_ORD: result = ordered; break;
        case ANVIL_FCMP_UEQ: result = unordered || a == b; break;
        case ANVIL_FCMP_UGT: result = unordered || a > b; break;
        case ANVIL_FCMP_UGE: result = unordered || a >= b; break;
        case ANVIL_FCMP_ULT: result = unordered || a < b; break;
        case ANVIL_FCMP_ULE: result = unordered || a <= b; break;
        case ANVIL_FCMP_UNE: result = unordered || a != b; break;
        case ANVIL_FCMP_UNO: result = unordered; break;
        case ANVIL_FCMP_TRUE: result = true; break;
        default: return NULL;
    }
    return anvil_const_i1(ctx, result);
}

enum { NEVER_NEGATIVE_DEPTH = 6 };

/* Whether the IEEE value `value` is never ordered below zero: a NaN, -0.0
 * or more.  A square root (NaN, -0.0 or more by IEEE 754), an absolute
 * value, an unsigned integer converted, x * x, and sums, products and
 * precision changes of such values (rounding keeps the sign; a product
 * with -0.0 is a zero, 0 * inf a NaN).  A quotient is not one: x / -0.0 is
 * -inf. */
static bool never_negative(const anvil_value_t *value, unsigned depth)
{
    if (anvil_opt_is_const_float(value))
        return !(anvil_opt_get_const_float(value) < 0.0);
    const anvil_instr_t *def = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!def || depth == 0)
        return false;
    switch (def->op) {
    case ANVIL_OP_FSQRT:
    case ANVIL_OP_FABS:
    case ANVIL_OP_UITOFP:
        return true;
    case ANVIL_OP_FPEXT:
    case ANVIL_OP_FPTRUNC:
        return never_negative(def->operands[0], depth - 1);
    case ANVIL_OP_FMUL:
        return def->operands[0] == def->operands[1] ||
               (never_negative(def->operands[0], depth - 1) && never_negative(def->operands[1], depth - 1));
    case ANVIL_OP_FADD:
        return never_negative(def->operands[0], depth - 1) && never_negative(def->operands[1], depth - 1);
    case ANVIL_OP_FMA:
        return (def->operands[0] == def->operands[1] ||
                (never_negative(def->operands[0], depth - 1) && never_negative(def->operands[1], depth - 1))) &&
               never_negative(def->operands[2], depth - 1);
    default:
        return false;
    }
}

/* A compare of a value never ordered below zero (never_negative) with a
 * constant c <= 0: `x < c` is false and its inverse `x u>= c` true, for
 * the operands in either order. */
static anvil_value_t *fold_fcmp_never_negative(anvil_ctx_t *ctx, anvil_fcmp_pred_t predicate, anvil_value_t *lhs, anvil_value_t *rhs)
{
    if (!anvil_fp_format_is_ieee(anvil_ctx_get_fp_format(ctx)))
        return NULL;
    bool swapped = anvil_opt_is_const_float(lhs) && !anvil_opt_is_const_float(rhs);
    anvil_value_t *x = swapped ? rhs : lhs, *c = swapped ? lhs : rhs;
    if (!anvil_opt_is_const_float(c) || !(anvil_opt_get_const_float(c) <= 0.0) || !never_negative(x, NEVER_NEGATIVE_DEPTH))
        return NULL;
    anvil_fcmp_pred_t below = swapped ? ANVIL_FCMP_OGT : ANVIL_FCMP_OLT, not_below;
    anvil_op_t inverse_op;
    if (!anvil_opt_inverse_compare(ANVIL_OP_FCMP, below, &inverse_op, &not_below))
        return NULL;
    if (predicate == below)
        return anvil_const_i1(ctx, false);
    if (predicate == not_below)
        return anvil_const_i1(ctx, true);
    return NULL;
}

/* Try to fold unary operations */
static anvil_value_t *try_fold_unop(anvil_ctx_t *ctx, anvil_op_t op,
                                     anvil_value_t *val, anvil_type_t *type)
{
    if (anvil_opt_is_const_int(val)) {
        int64_t v = anvil_opt_get_const_int(val);
        
        switch (op) {
            case ANVIL_OP_NEG: {
                unsigned bits = type_int_bits(type);
                uint64_t result = (UINT64_C(0) - (uint64_t)v) &
                                  anvil_opt_width_mask(bits);
                return anvil_opt_make_const_int(ctx, type, (int64_t)result);
            }
            case ANVIL_OP_NOT: return anvil_opt_make_const_int(ctx, type, ~v);
            case ANVIL_OP_CTPOP:
            case ANVIL_OP_CTLZ:
            case ANVIL_OP_CTTZ:
            case ANVIL_OP_BSWAP:
                return anvil_opt_make_const_int(ctx, type, (int64_t)anvil_opt_bit_operation(op, (uint64_t)v, type_int_bits(type)));
            case ANVIL_OP_ABS: {
                unsigned bits = type_int_bits(type);
                int64_t value = anvil_opt_sign_extend((uint64_t)v, bits);
                uint64_t result = (value < 0 ? UINT64_C(0) - (uint64_t)value : (uint64_t)value) & anvil_opt_width_mask(bits);
                return anvil_opt_make_const_int(ctx, type, (int64_t)result);
            }
            default: break;
        }
    }
    
    if (anvil_opt_is_const_float(val)) {
        /* The host's IEEE results are the target's only where its f32 and
         * f64 are IEEE 754 (anvil_fp_format_is_ieee). */
        if (!anvil_fp_format_is_ieee(anvil_ctx_get_fp_format(ctx))) return NULL;
        double v = anvil_opt_get_const_float(val);
        
        switch (op) {
            case ANVIL_OP_FNEG: return anvil_opt_make_const_float(ctx, type, -v);
            case ANVIL_OP_FABS: return anvil_opt_make_const_float(ctx, type, fabs(v));
            /* Correctly rounded on the host as on the target; a NaN's sign
             * and payload are the target's, so negatives stay. */
            case ANVIL_OP_FSQRT:
                return v >= 0.0 ? anvil_opt_make_const_float(ctx, type, sqrt(v)) : NULL;
            default: break;
        }
    }
    
    return NULL;
}

/* SITOFP or UITOFP of a constant.  An IEEE 754 type rounds to nearest as
 * the host does; an HFP one takes the value only when it is exact there:
 * below 2^24 in a short HFP, and up to 2^53 in a long one (exact in 14 hex
 * digits; the value passes through a host double). */
static anvil_value_t *try_fold_int_to_fp(anvil_ctx_t *ctx, anvil_op_t op, anvil_value_t *val, anvil_type_t *type)
{
    unsigned bits = type_int_bits(val->type);
    /* The source's signedness is the conversion's (anvil_sem_cast_types; an i1 is unsigned): nothing to fold otherwise. */
    bool is_signed = val->type->is_signed;
    if (!bits || !type || (type->kind != ANVIL_TYPE_F32 && type->kind != ANVIL_TYPE_F64) || is_signed != (op == ANVIL_OP_SITOFP))
        return NULL;
    uint64_t raw = anvil_const_int_bits(val);
    int64_t value = is_signed ? anvil_opt_sign_extend(raw, bits) : 0;
    bool single = type->kind == ANVIL_TYPE_F32;
    double converted = single ? (is_signed ? (double)(float)value : (double)(float)raw) : (is_signed ? (double)value : (double)raw);
    if (!anvil_fp_format_is_ieee(anvil_ctx_get_fp_format(ctx))) {
        uint64_t magnitude = is_signed ? anvil_opt_magnitude(value) : raw;
        if (single ? magnitude >= (UINT64_C(1) << ANVIL_HFP_SHORT_FRACTION_BITS) : magnitude > (UINT64_C(1) << DBL_MANT_DIG))
            return NULL;
    }
    return anvil_opt_make_const_float(ctx, type, converted);
}

anvil_value_t *anvil_opt_fold_integer(anvil_ctx_t *ctx, const anvil_instr_t *instr, anvil_value_t *left, anvil_value_t *right)
{
    if (!instr || !instr->result || !anvil_opt_is_const_int(left))
        return NULL;

    switch (instr->op)
    {
        case ANVIL_OP_ADD:
        case ANVIL_OP_SUB:
        case ANVIL_OP_MUL:
        case ANVIL_OP_UMULH:
        case ANVIL_OP_SMULH:
        case ANVIL_OP_SDIV:
        case ANVIL_OP_UDIV:
        case ANVIL_OP_SMOD:
        case ANVIL_OP_UMOD:
        case ANVIL_OP_AND:
        case ANVIL_OP_OR:
        case ANVIL_OP_XOR:
        case ANVIL_OP_SHL:
        case ANVIL_OP_SHR:
        case ANVIL_OP_SAR:
        case ANVIL_OP_ROTL:
        case ANVIL_OP_SMIN:
        case ANVIL_OP_SMAX:
        case ANVIL_OP_UMIN:
        case ANVIL_OP_UMAX:
            return try_fold_binop_int(ctx, instr->op, left, right, instr->result->type);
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
            return try_fold_cmp(ctx, instr->op, left, right);
        case ANVIL_OP_NEG:
        case ANVIL_OP_ABS:
        case ANVIL_OP_NOT:
        case ANVIL_OP_CTPOP:
        case ANVIL_OP_CTLZ:
        case ANVIL_OP_CTTZ:
        case ANVIL_OP_BSWAP:
            return try_fold_unop(ctx, instr->op, left, instr->result->type);
        case ANVIL_OP_TRUNC:
        case ANVIL_OP_ZEXT:
        case ANVIL_OP_SEXT:
        case ANVIL_OP_BITCAST:  /* integer to integer of the same width */
        {
            unsigned source_bits = type_int_bits(left->type);
            unsigned target_bits = type_int_bits(instr->result->type);
            if (!source_bits || !target_bits)
                return NULL;

            uint64_t bits = anvil_const_int_bits(left);
            if (instr->op == ANVIL_OP_SEXT)
                bits = (uint64_t)anvil_opt_sign_extend(bits, source_bits);

            bits &= anvil_opt_width_mask(target_bits);
            if (target_bits == 1)
                return anvil_const_i1(ctx, bits != 0);

            return anvil_opt_make_const_int(ctx, instr->result->type, (int64_t)bits);
        }
        default:
            return NULL;
    }
}

/* Main constant folding pass */
/* A constant addend as a direction and a magnitude: +c or -c, for `op`
 * (ADD or SUB) and the constant's value in the type's signedness. */
static void constant_term(anvil_op_t op, const anvil_value_t *constant, unsigned bits, bool is_signed, bool *negative, uint64_t *magnitude)
{
    uint64_t value = (uint64_t)constant->data.i & anvil_opt_width_mask(bits);
    int64_t signed_value = anvil_opt_sign_extend(value, bits);
    bool below_zero = is_signed && signed_value < 0;
    *magnitude = below_zero ? anvil_opt_magnitude(signed_value) : value;
    *negative = below_zero != (op == ANVIL_OP_SUB);
}

/* (x +- c1) +- c2 as x +- (c1 +- c2), modulo the width: x itself when the
 * constants cancel, else the instruction rewritten in place.  When both had
 * no-wrap, the final exact value is unchanged and the new form has no
 * intermediate one, so the flag stays if the combined constant fits. */
static bool fold_constant_chain(anvil_ctx_t *ctx, anvil_instr_t *instr, anvil_value_t **replacement)
{
    anvil_type_t *type = instr->result->type;
    if ((instr->op != ANVIL_OP_ADD && instr->op != ANVIL_OP_SUB) || !anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_I1 ||
        !anvil_opt_is_const_int(instr->operands[1]) || instr->operands[0]->kind != ANVIL_VAL_INSTR)
        return false;
    anvil_instr_t *inner = instr->operands[0]->data.instr;
    if ((inner->op != ANVIL_OP_ADD && inner->op != ANVIL_OP_SUB) || inner->num_operands != 2 || !anvil_opt_is_const_int(inner->operands[1]) ||
        !anvil_types_equal(inner->result->type, type))
        return false;

    unsigned bits = type_int_bits(type);
    bool is_signed = type->is_signed, first_negative, second_negative;
    uint64_t first, second;
    constant_term(inner->op, inner->operands[1], bits, is_signed, &first_negative, &first);
    constant_term(instr->op, instr->operands[1], bits, is_signed, &second_negative, &second);
    bool negative = first_negative, exact = true;
    uint64_t magnitude;
    if (first_negative == second_negative) {
        magnitude = first + second;
        exact = magnitude >= first;
    } else if (first >= second) {
        magnitude = first - second;
    } else {
        magnitude = second - first;
        negative = second_negative;
    }
    uint64_t limit = is_signed ? anvil_opt_width_mask(bits) >> 1 : anvil_opt_width_mask(bits);
    bool fits = exact && magnitude <= limit;
    if (!fits) {
        uint64_t wrapped = (negative ? UINT64_C(0) - magnitude : magnitude) & anvil_opt_width_mask(bits);
        negative = false;
        magnitude = wrapped;
    }
    if (!magnitude) {
        *replacement = inner->operands[0];
        return true;
    }
    anvil_value_t *constant = anvil_opt_make_const_int(ctx, type, (int64_t)magnitude);
    if (!constant)
        return false;
    instr->no_wrap = fits && instr->no_wrap && inner->no_wrap;
    instr->op = negative ? ANVIL_OP_SUB : ANVIL_OP_ADD;
    instr->operands[0] = inner->operands[0];
    instr->operands[1] = constant;
    return true;
}

/* x - (x & c) is x & ~c: the AND keeps a subset of x's bits, so the
 * subtraction borrows nothing (n - n mod 2^k, the end of a loop's whole
 * vector steps).  Rewrites `instr` in place (changed); an error only on
 * allocation failure. */
static anvil_pass_result_t fold_masked_difference(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    if (instr->op != ANVIL_OP_SUB || instr->num_operands != 2 || !anvil_opt_int_width(instr->result) || instr->operands[1]->kind != ANVIL_VAL_INSTR)
        return ANVIL_PASS_RUN_UNCHANGED;
    const anvil_instr_t *masked = instr->operands[1]->data.instr;
    if (masked->op != ANVIL_OP_AND || masked->num_operands != 2 || masked->operands[0] != instr->operands[0] ||
        masked->operands[1]->kind != ANVIL_VAL_CONST_INT)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_value_t *kept = anvil_opt_make_const_int(ctx, instr->result->type, (int64_t)~masked->operands[1]->data.u);
    if (!kept)
        return ANVIL_PASS_RUN_ERROR;
    instr->op = ANVIL_OP_AND;
    instr->operands[1] = kept;
    instr->no_wrap = false;
    return ANVIL_PASS_RUN_CHANGED;
}

/* ((x >> a) & m) << b, either right shift r, is x & (m << b) where a is b:
 * the left shift drops the bits the right one brought in and clears those
 * it dropped.  Otherwise it is (x r (a - b)) & (m << b) for a > b, or
 * (x << (b - a)) & (m << b), two operations for three where the AND and
 * the right shift (and `cast`) have no other reader.  `inner` is the SHL
 * `instr`'s operand, or the operand of `cast`, a bitcast between integers
 * of the width there; x is then cast first.  Rewrites `instr` in place;
 * an allocation failure changes nothing and leaves the context's error,
 * which anvil_pass_const_fold returns. */
static bool fold_masked_shift(anvil_ctx_t *ctx, anvil_instr_t *instr, const anvil_instr_t *cast, const anvil_instr_t *inner, unsigned bits)
{
    anvil_type_t *type = instr->result->type;
    if (inner->op != ANVIL_OP_AND || inner->num_operands != 2 || !anvil_opt_is_const_int(inner->operands[1]) ||
        inner->operands[0]->kind != ANVIL_VAL_INSTR || !bits)
        return false;
    const anvil_instr_t *shift = inner->operands[0]->data.instr;
    if ((shift->op != ANVIL_OP_SHR && shift->op != ANVIL_OP_SAR) || shift->num_operands != 2 || !anvil_opt_is_const_int(shift->operands[1]) ||
        !anvil_types_equal(shift->result->type, inner->result->type))
        return false;
    uint64_t left = anvil_const_int_unsigned_value(instr->operands[1]), right = anvil_const_int_unsigned_value(shift->operands[1]);
    if (left == 0 || left >= bits || right == 0 || right >= bits)
        return false;
    const anvil_func_t *func = instr->parent ? instr->parent->parent : NULL;
    if (left != right && (!func || anvil_opt_count_readers(func, inner->result, 2) != 1 || anvil_opt_count_readers(func, shift->result, 2) != 1 ||
                          (cast && anvil_opt_count_readers(func, cast->result, 2) != 1)))
        return false;
    uint64_t moved = (anvil_const_int_unsigned_value(inner->operands[1]) << left) & anvil_opt_width_mask(bits);
    anvil_value_t *mask = anvil_opt_make_const_int(ctx, type, (int64_t)moved);
    anvil_value_t *count = left == right ? NULL : anvil_opt_make_const_int(ctx, instr->operands[1]->type, (int64_t)(left > right ? left - right : right - left));
    anvil_instr_t *recast = cast ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, type, shift->operands[0], NULL, "masked.source") : NULL;
    anvil_value_t *source = cast ? (recast ? recast->result : NULL) : shift->operands[0];
    anvil_instr_t *rest = left != right ? anvil_opt_make_binary(ctx, right > left ? shift->op : ANVIL_OP_SHL, type, source, count, "shift.rest") : NULL;
    if (!mask || !source || (left != right && !rest))
        return false;
    if (recast)
        anvil_opt_insert_before(instr, recast);
    if (rest) {
        anvil_opt_insert_before(instr, rest);
        source = rest->result;
    }
    instr->op = ANVIL_OP_AND;
    instr->operands[0] = source;
    instr->operands[1] = mask;
    instr->no_wrap = false;
    return true;
}

/* A shift by a constant of a shift by a constant, each below the width w:
 * two shifts one way are one by the sum (zero from w on; an arithmetic
 * one stops at w - 1), and a shift back by the same count clears what the
 * first shifted out: (x >> c) << c is x & (-1 << c), (x << c) >>u c is
 * x & (-1 >>u c), where the first shift has no other reader.  A bitcast
 * between integers of the width may sit between the shifts (a value
 * shifted as signed, then as unsigned); x is then cast first.  Rewrites `instr` in place, or sets *replacement to zero; an
 * allocation failure changes nothing and leaves the context's error, which
 * anvil_pass_const_fold returns. */
static bool fold_shift_chain(anvil_ctx_t *ctx, anvil_instr_t *instr, anvil_value_t **replacement)
{
    anvil_type_t *type = instr->result->type;
    if (!anvil_op_is_shift(instr->op) || !anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_I1 || !anvil_opt_is_const_int(instr->operands[1]) ||
        instr->operands[0]->kind != ANVIL_VAL_INSTR)
        return false;
    anvil_instr_t *inner = instr->operands[0]->data.instr;
    unsigned bits = type_int_bits(type);
    const anvil_instr_t *cast = NULL;
    const anvil_value_t *source = anvil_opt_integer_reinterpretation(inner);
    if (source && source->kind == ANVIL_VAL_INSTR) {
        cast = inner;
        inner = source->data.instr;
    }
    if (instr->op == ANVIL_OP_SHL && fold_masked_shift(ctx, instr, cast, inner, bits))
        return true;
    if (!anvil_op_is_shift(inner->op) || inner->num_operands != 2 || !anvil_opt_is_const_int(inner->operands[1]) ||
        !anvil_types_equal(inner->result->type, cast ? cast->operands[0]->type : type) || !bits)
        return false;
    uint64_t first = anvil_const_int_unsigned_value(inner->operands[1]), second = anvil_const_int_unsigned_value(instr->operands[1]);
    if (first >= bits || second >= bits || !first || !second)
        return false;
    anvil_value_t *amount = NULL, *mask = NULL;
    if (inner->op == instr->op) {
        uint64_t sum = first + second;
        if (sum >= bits && instr->op != ANVIL_OP_SAR) {
            *replacement = anvil_opt_make_const_int(ctx, type, 0);
            return *replacement != NULL;
        }
        amount = anvil_opt_make_const_int(ctx, instr->operands[1]->type, (int64_t)(sum < bits ? sum : bits - 1));
    } else if (first == second && (instr->op == ANVIL_OP_SHL || inner->op == ANVIL_OP_SHL) && instr->op != ANVIL_OP_SAR) {
        /* The mask replaces both shifts only where nothing else reads the
         * first: otherwise it is one more operation beside it, and the shift
         * back may fold into the operand of the instruction reading it. */
        const anvil_func_t *func = instr->parent ? instr->parent->parent : NULL;
        if (!func || anvil_opt_count_readers(func, inner->result, 2) != 1 || (cast && anvil_opt_count_readers(func, cast->result, 2) != 1))
            return false;
        uint64_t kept = instr->op == ANVIL_OP_SHL ? anvil_opt_width_mask(bits) << first : anvil_opt_width_mask(bits) >> first;
        mask = anvil_opt_make_const_int(ctx, type, (int64_t)(kept & anvil_opt_width_mask(bits)));
    } else {
        return false;
    }
    anvil_instr_t *recast = cast ? anvil_opt_make_instr(ctx, ANVIL_OP_BITCAST, type, inner->operands[0], NULL, "chain.source") : NULL;
    if ((!amount && !mask) || (cast && !recast))
        return false;
    if (recast)
        anvil_opt_insert_before(instr, recast);
    if (amount) {
        instr->operands[1] = amount;
    } else {
        instr->op = ANVIL_OP_AND;
        instr->operands[1] = mask;
    }
    instr->operands[0] = recast ? recast->result : inner->operands[0];
    instr->no_wrap = false;
    return true;
}

/* An integer cast of an integer cast reads the first cast's source: an
 * extension of an extension of one kind is one (sext of a zext is the
 * zext: its top bit is clear), a truncation of a truncation one, and a
 * truncation of an extension the source itself, its truncation or its
 * extension.  Rewrites `instr` in place, or sets *replacement to the
 * source when the cast does nothing. */
static bool fold_cast_chain(anvil_instr_t *instr, anvil_value_t **replacement)
{
    if ((instr->op != ANVIL_OP_SEXT && instr->op != ANVIL_OP_ZEXT && instr->op != ANVIL_OP_TRUNC) || instr->num_operands != 1 ||
        instr->operands[0]->kind != ANVIL_VAL_INSTR)
        return false;
    anvil_instr_t *inner = instr->operands[0]->data.instr;
    if ((inner->op != ANVIL_OP_SEXT && inner->op != ANVIL_OP_ZEXT && inner->op != ANVIL_OP_TRUNC) || inner->num_operands != 1 || !inner->result)
        return false;
    anvil_value_t *source = inner->operands[0];
    if (!anvil_type_is_integer(source->type) || !anvil_type_is_integer(inner->result->type) || !anvil_type_is_integer(instr->result->type))
        return false;
    unsigned source_bits = type_int_bits(source->type), middle_bits = type_int_bits(inner->result->type), bits = type_int_bits(instr->result->type);
    anvil_op_t op;
    if (instr->op != ANVIL_OP_TRUNC) {
        if (inner->op == ANVIL_OP_TRUNC || middle_bits <= source_bits || (instr->op == ANVIL_OP_ZEXT && inner->op == ANVIL_OP_SEXT))
            return false;
        op = inner->op;
    } else if (inner->op == ANVIL_OP_TRUNC) {
        op = ANVIL_OP_TRUNC;
    } else {
        if (middle_bits <= source_bits)
            return false;
        if (bits == source_bits) {
            if (!anvil_types_equal(source->type, instr->result->type))
                return false;
            *replacement = source;
            return true;
        }
        op = bits < source_bits ? ANVIL_OP_TRUNC : inner->op;
    }
    instr->no_wrap = op == ANVIL_OP_TRUNC && inner->op == ANVIL_OP_TRUNC && instr->no_wrap && inner->no_wrap;
    instr->op = op;
    instr->operands[0] = source;
    return true;
}

/* Whether `reader` is the only instruction reading `value`. */
static bool only_reader(const anvil_opt_uses_t *uses, const anvil_value_t *value, const anvil_instr_t *reader)
{
    size_t cursor = 0;
    bool indexed = true;
    for (const anvil_instr_t *listed; (listed = anvil_opt_uses_next_reader(uses, value, &cursor, &indexed));) {
        for (size_t o = 0; listed != reader && o < listed->num_operands; o++)
            if (listed->operands[o] == value)
                return false;
    }
    return indexed || anvil_opt_count_readers(uses->func, value, 2) == 1;
}

/* BSWAP of a BSWAP of the same type: its operand. */
static anvil_value_t *byte_swap_undone(const anvil_instr_t *instr)
{
    const anvil_value_t *operand = instr->operands[0];
    const anvil_instr_t *inner = operand->kind == ANVIL_VAL_INSTR ? operand->data.instr : NULL;
    return inner && inner->op == ANVIL_OP_BSWAP && inner->num_operands == 1 && anvil_types_equal(inner->operands[0]->type, instr->result->type)
               ? inner->operands[0]
               : NULL;
}

/* -(-x) is x; -select(c, a, b), the select read by the negation alone, is
 * select(c, -a, -b) where each arm's negation folds (a negation, or a
 * constant).  False when nothing folds or an allocation fails, the
 * instruction kept. */
static bool fold_negation(anvil_ctx_t *ctx, const anvil_opt_uses_t *uses, anvil_instr_t *instr, anvil_value_t **replacement)
{
    anvil_value_t *operand = instr->operands[0];
    const anvil_instr_t *inner = operand->kind == ANVIL_VAL_INSTR ? operand->data.instr : NULL;
    if (!inner || !anvil_type_is_integer(instr->result->type))
        return false;
    if (inner->op == ANVIL_OP_NEG && inner->num_operands == 1 && anvil_types_equal(inner->operands[0]->type, instr->result->type)) {
        *replacement = inner->operands[0];
        return true;
    }
    if (inner->op != ANVIL_OP_SELECT || inner->num_operands != 3 || !only_reader(uses, operand, instr))
        return false;
    anvil_value_t *arms[2];
    for (size_t arm = 0; arm < 2; arm++) {
        anvil_value_t *value = inner->operands[arm + 1];
        const anvil_instr_t *negation = value->kind == ANVIL_VAL_INSTR && value->data.instr->op == ANVIL_OP_NEG ? value->data.instr : NULL;
        if (negation && negation->num_operands == 1 && anvil_types_equal(negation->operands[0]->type, instr->result->type))
            arms[arm] = negation->operands[0];
        else if (!(arms[arm] = anvil_opt_is_const_int(value) ? try_fold_unop(ctx, ANVIL_OP_NEG, value, instr->result->type) : NULL))
            return false;
    }
    if (!anvil_instr_reserve_operands(instr, 3))
        return false;
    instr->op = ANVIL_OP_SELECT;
    instr->operands[0] = inner->operands[0];
    instr->operands[1] = arms[0];
    instr->operands[2] = arms[1];
    instr->num_operands = 3;
    instr->no_wrap = false;
    return true;
}

/* gep T (gep S p, c...), 0, j... is gep S p, c..., j... when the inner walk
 * ends at T with constant indices only (a struct_gep S p, k walks as
 * gep S p, 0, k): one address, the constants one offset (a[1][2] a
 * displacement, not a register).  A variable inner index stays apart: its
 * address may be shared or loop-invariant (a row of a[i][j]).  The inner
 * GEP stays for its other readers. */
static bool fold_gep_chain(anvil_ctx_t *ctx, anvil_instr_t *outer)
{
    if (outer->op != ANVIL_OP_GEP || outer->num_operands < 2 || !outer->aux_type || outer->operands[0]->kind != ANVIL_VAL_INSTR ||
        outer->operands[1]->kind != ANVIL_VAL_CONST_INT || outer->operands[1]->data.i != 0)
        return false;
    anvil_instr_t *inner = outer->operands[0]->data.instr;
    if ((inner->op != ANVIL_OP_GEP && inner->op != ANVIL_OP_STRUCT_GEP) || inner->num_operands < 2 || !inner->aux_type || !inner->result ||
        inner->result->type->kind != ANVIL_TYPE_PTR || !anvil_types_equal(inner->result->type->data.pointee, outer->aux_type))
        return false;
    for (size_t i = 1; i < inner->num_operands; i++)
        if (inner->operands[i]->kind != ANVIL_VAL_CONST_INT)
            return false;
    bool field = inner->op == ANVIL_OP_STRUCT_GEP;
    size_t inner_indices = field ? 2 : inner->num_operands - 1, outer_indices = outer->num_operands - 2;
    size_t count = 1 + inner_indices + outer_indices;
    anvil_value_t *zero = field ? anvil_opt_make_const_int(ctx, inner->operands[1]->type, 0) : NULL;
    anvil_value_t **operands = malloc(count * sizeof(*operands));
    if ((field && !zero) || !operands || !anvil_instr_reserve_operands(outer, count)) {
        free(operands);
        return false;
    }
    size_t k = 0;
    operands[k++] = inner->operands[0];
    if (field)
        operands[k++] = zero;
    for (size_t i = 1; i < inner->num_operands; i++)
        operands[k++] = inner->operands[i];
    for (size_t i = 2; i < outer->num_operands; i++)
        operands[k++] = outer->operands[i];
    for (size_t i = 0; i < count; i++)
        outer->operands[i] = operands[i];
    outer->num_operands = count;
    outer->aux_type = inner->aux_type;
    free(operands);
    return true;
}

/* bitcast(bitcast x) is one bitcast of x (reinterpretations compose), and
 * a bitcast to the type its operand has is the operand: a function
 * pointer passed through them is the function again, so its call is
 * direct (and may be inlined). */
static bool fold_bitcast(anvil_instr_t *instr, anvil_value_t **folded)
{
    bool changed = false;
    anvil_value_t *source = instr->operands[0];
    while (source->kind == ANVIL_VAL_INSTR && source->data.instr->op == ANVIL_OP_BITCAST && source->data.instr->num_operands == 1) {
        source = source->data.instr->operands[0];
        instr->operands[0] = source;
        changed = true;
    }
    if (anvil_types_equal(source->type, instr->result->type)) {
        *folded = source;
        return true;
    }
    return changed;
}


/* b == 0 or != 1 is !b, b != 0 or == 1 is b, for b a boolean or its zero
 * extension; !b only for b an integer compare, as its inverse compare
 * (C's !(a < b) is a >= b; an FP compare's inverse would not raise the
 * exceptions it does). */
static anvil_value_t *fold_boolean_compare(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_value_t *lhs = instr->operands[0], *rhs = instr->operands[1];
    const anvil_instr_t *widened = lhs->kind == ANVIL_VAL_INSTR ? lhs->data.instr : NULL;
    anvil_value_t *boolean = lhs->type->kind == ANVIL_TYPE_I1 ? lhs
                           : widened && widened->op == ANVIL_OP_ZEXT && widened->num_operands == 1 && widened->operands[0]->type->kind == ANVIL_TYPE_I1
                               ? widened->operands[0]
                               : NULL;
    if ((instr->op != ANVIL_OP_CMP_EQ && instr->op != ANVIL_OP_CMP_NE) || !boolean || (!anvil_opt_is_int_constant(rhs, 0) && !anvil_opt_is_int_constant(rhs, 1)))
        return NULL;
    bool same = (instr->op == ANVIL_OP_CMP_NE) == anvil_opt_is_int_constant(rhs, 0);
    if (same)
        return boolean;
    const anvil_instr_t *compare = boolean->kind == ANVIL_VAL_INSTR ? boolean->data.instr : NULL;
    anvil_op_t inverse;
    anvil_fcmp_pred_t inverse_pred;
    if (!compare || compare->num_operands != 2 || compare->op == ANVIL_OP_FCMP ||
        !anvil_opt_inverse_compare(compare->op, compare->fcmp_pred, &inverse, &inverse_pred))
        return NULL;
    anvil_instr_t *negated = anvil_opt_make_instr(ctx, inverse, instr->result->type, compare->operands[0], compare->operands[1], "not");
    if (!negated)
        return NULL;
    negated->fcmp_pred = inverse_pred;
    anvil_opt_insert_before(instr, negated);
    return negated->result;
}

/* The compare a zero extension of an i1 (`value`) extends, or NULL. */
static const anvil_instr_t *extended_compare(const anvil_value_t *value)
{
    const anvil_instr_t *extension = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    const anvil_value_t *bit = extension && extension->op == ANVIL_OP_ZEXT && extension->num_operands == 1 ? extension->operands[0] : NULL;
    const anvil_instr_t *compare = bit && bit->kind == ANVIL_VAL_INSTR ? bit->data.instr : NULL;
    return compare && anvil_op_is_compare(compare->op) && compare->num_operands == 2 ? compare : NULL;
}

/* v op 0 for v the three-way compare (p > q) - (p < q) (the zero extensions of two compares, both signed or both
 * unsigned): p op q, in the compares' order. */
static anvil_value_t *fold_three_way_compare(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    const anvil_instr_t *difference = instr->operands[0]->kind == ANVIL_VAL_INSTR ? instr->operands[0]->data.instr : NULL;
    if (!anvil_opt_is_int_constant(instr->operands[1], 0) || anvil_op_is_unsigned_compare(instr->op) || !difference ||
        difference->op != ANVIL_OP_SUB || difference->num_operands != 2)
        return NULL;
    const anvil_instr_t *greater = extended_compare(difference->operands[0]), *less = extended_compare(difference->operands[1]);
    if (!greater || !less || !anvil_opt_same_operand(greater->operands[0], less->operands[0]) ||
        !anvil_opt_same_operand(greater->operands[1], less->operands[1]))
        return NULL;
    bool is_unsigned = greater->op == ANVIL_OP_CMP_UGT;
    if ((greater->op != ANVIL_OP_CMP_GT && !is_unsigned) || less->op != (is_unsigned ? ANVIL_OP_CMP_ULT : ANVIL_OP_CMP_LT))
        return NULL;
    anvil_op_t op = is_unsigned ? anvil_op_unsigned_order(instr->op) : instr->op;
    anvil_instr_t *compare = anvil_opt_make_instr(ctx, op, instr->result->type, greater->operands[0], greater->operands[1], "order");
    if (!compare)
        return NULL;
    anvil_opt_insert_before(instr, compare);
    return compare->result;
}

/* `x op 1` for op ADD or SUB, x in *base. */
static bool steps_by_one(const anvil_value_t *value, anvil_op_t op, anvil_value_t **base)
{
    const anvil_instr_t *step = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!step || step->op != op || step->num_operands != 2 || !anvil_opt_is_int_constant(step->operands[1], 1))
        return false;
    *base = step->operands[0];
    return true;
}

/* Whether no-wrap `instr` keeps its flag's promise on constant operands
 * `left` and `right`: an add, sub, mul or negation whose exact result
 * fits (the other no-wrap operations, exact ones, are not folded here). */
static bool exact_on_constants(const anvil_instr_t *instr, const anvil_value_t *left, const anvil_value_t *right)
{
    unsigned width = anvil_type_bit_width(instr->result->type);
    bool is_unsigned = !instr->result->type->is_signed;
    if (instr->op == ANVIL_OP_NEG)
        return anvil_opt_facts_exact(ANVIL_OP_SUB, anvil_opt_facts_constant(0, width), anvil_opt_facts_constant(left->data.u, width), width, is_unsigned);
    if ((instr->op != ANVIL_OP_ADD && instr->op != ANVIL_OP_SUB && instr->op != ANVIL_OP_MUL) || !right)
        return false;
    return anvil_opt_facts_exact(instr->op, anvil_opt_facts_constant(left->data.u, width), anvil_opt_facts_constant(right->data.u, width), width,
                                 is_unsigned);
}

/* The constant integer `value` is when `x` is zero, through integer
 * operations of x and constants (NULL: not one).  A no-wrap operation
 * counts only where its exact result at zero fits: the arm then replaces
 * the select at zero too. */
static anvil_value_t *value_at_zero(anvil_ctx_t *ctx, anvil_value_t *value, const anvil_value_t *x, unsigned depth)
{
    if (value == x)
        return anvil_opt_make_const_int(ctx, x->type, 0);
    if (value->kind == ANVIL_VAL_CONST_INT)
        return value;
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!instr || !depth || instr->num_operands < 1 || instr->num_operands > 2 || !anvil_type_is_integer(value->type))
        return NULL;
    anvil_value_t *left = value_at_zero(ctx, instr->operands[0], x, depth - 1);
    anvil_value_t *right = instr->num_operands == 2 ? value_at_zero(ctx, instr->operands[1], x, depth - 1) : NULL;
    if (!left || (instr->num_operands == 2 && !right) || (instr->no_wrap && !exact_on_constants(instr, left, right)))
        return NULL;
    return anvil_opt_fold_integer(ctx, instr, left, right);
}

/* The ZEXT of a boolean that defines `value`, or NULL. */
static const anvil_instr_t *defining_zext_of_bool(const anvil_value_t *value)
{
    const anvil_instr_t *def = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!def || def->op != ANVIL_OP_ZEXT || def->num_operands != 1 || !def->operands[0]->type || def->operands[0]->type->kind != ANVIL_TYPE_I1)
        return NULL;
    return def;
}

anvil_op_t anvil_opt_min_max_of(anvil_op_t compare, const anvil_value_t *p, const anvil_value_t *q, const anvil_value_t *chosen,
                                const anvil_value_t *other)
{
    if (!anvil_op_is_order_compare(compare) || !((chosen == p && other == q) || (chosen == q && other == p)))
        return ANVIL_OP_NOP;
    bool greater = compare == ANVIL_OP_CMP_GT || compare == ANVIL_OP_CMP_GE || compare == ANVIL_OP_CMP_UGT || compare == ANVIL_OP_CMP_UGE;
    bool unsigned_order = anvil_op_is_unsigned_compare(compare);
    if (greater == (chosen == p))
        return unsigned_order ? ANVIL_OP_UMAX : ANVIL_OP_SMAX;
    return unsigned_order ? ANVIL_OP_UMIN : ANVIL_OP_SMIN;
}

/* A select of a comparison of its arms as their minimum or maximum, in
 * place, where the target prices it: on vectors, or on two scalar
 * variables (a bound against a constant stays a select, the clamp and
 * saturation recognizers' form). */
static bool select_min_max(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_value_t *condition = instr->operands[0], *then = instr->operands[1], *otherwise = instr->operands[2];
    anvil_type_t *type = instr->result->type;
    const anvil_instr_t *compare = condition->kind == ANVIL_VAL_INSTR ? condition->data.instr : NULL;
    bool lanes = type->kind == ANVIL_TYPE_VECTOR;
    if (!compare || compare->num_operands != 2 || (!lanes && (anvil_opt_is_const_int(then) || anvil_opt_is_const_int(otherwise))))
        return false;
    anvil_op_t extreme = anvil_opt_min_max_of(compare->op, compare->operands[0], compare->operands[1], then, otherwise);
    if (extreme == ANVIL_OP_NOP || !anvil_vector_shape_cost(ctx, extreme, type, lanes ? ANVIL_VECTOR_SHAPE_LANES : ANVIL_VECTOR_SHAPE_SCALAR))
        return false;
    instr->op = extreme;
    instr->operands[0] = then;
    instr->operands[1] = otherwise;
    instr->num_operands = 2;
    return true;
}

/* Whether `value` is -x: neg x, or 0 - x. */
static bool negation_of(const anvil_value_t *value, const anvil_value_t *x)
{
    const anvil_instr_t *instr = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!instr)
        return false;
    if (instr->op == ANVIL_OP_NEG)
        return instr->num_operands == 1 && instr->operands[0] == x;
    return instr->op == ANVIL_OP_SUB && instr->num_operands == 2 && instr->operands[1] == x && anvil_opt_is_int_constant(instr->operands[0], 0);
}

/* How write_abs forms the sign mask s of a type's value. */
typedef enum { ABS_NONE, ABS_SHIFT, ABS_COMPARE, ABS_LOGICAL, ABS_AT_LEAST } abs_form_t;

/* The sign mask of x (all ones in a negative value or lane, else zero):
 * x >> (w - 1) arithmetic, which every integer scalar has (a value in a
 * register pair among them); lanes without that shift take x < 0 (signed
 * lanes) or 0 - (x >>u (w - 1)), zero being x ^ x, or x >=u a broadcast of
 * the sign bit (unsigned lanes).  `cost` is the lanes' whole sequence with
 * (x ^ s) - s; ABS_NONE when the target prices none of these. */
static abs_form_t abs_form(anvil_ctx_t *ctx, anvil_type_t *type, unsigned *cost)
{
    *cost = 0;
    if (type->kind != ANVIL_TYPE_VECTOR)
        return ABS_SHIFT;
    bool is_signed = type->data.vector.element->is_signed;
    unsigned flip = anvil_vector_shape_cost(ctx, ANVIL_OP_XOR, type, ANVIL_VECTOR_SHAPE_LANES);
    unsigned subtract = anvil_vector_shape_cost(ctx, ANVIL_OP_SUB, type, ANVIL_VECTOR_SHAPE_LANES);
    if (!flip || !subtract)
        return ABS_NONE;
    unsigned shift = anvil_vector_shape_cost(ctx, ANVIL_OP_SAR, type, ANVIL_VECTOR_SHAPE_UNIFORM);
    unsigned less = is_signed ? anvil_vector_shape_cost(ctx, ANVIL_OP_CMP_LT, type, ANVIL_VECTOR_SHAPE_LANES) : 0;
    unsigned logical = anvil_vector_shape_cost(ctx, ANVIL_OP_SHR, type, ANVIL_VECTOR_SHAPE_UNIFORM);
    unsigned splat = is_signed ? 0 : anvil_vector_operation_cost(ctx, ANVIL_OP_SPLAT, type);
    unsigned at_least = splat ? anvil_vector_shape_cost(ctx, ANVIL_OP_CMP_UGE, type, ANVIL_VECTOR_SHAPE_LANES) : 0;
    abs_form_t form = shift ? ABS_SHIFT : less ? ABS_COMPARE : logical ? ABS_LOGICAL : at_least ? ABS_AT_LEAST : ABS_NONE;
    unsigned mask = form == ABS_SHIFT ? shift : form == ABS_COMPARE ? flip + less : form == ABS_LOGICAL ? flip + logical + subtract : splat + at_least;
    *cost = form == ABS_NONE ? 0 : mask + flip + subtract;
    return form;
}

unsigned anvil_opt_abs_lanes_cost(anvil_ctx_t *ctx, anvil_type_t *vector)
{
    unsigned own = anvil_vector_shape_cost(ctx, ANVIL_OP_ABS, vector, ANVIL_VECTOR_SHAPE_LANES), written;
    if (own)
        return own;
    return abs_form(ctx, vector, &written) == ABS_NONE ? 0 : written;
}

/* |x| written in place of `instr` (its result x's type) as (x ^ s) - s,
 * the operations of the sign mask s (abs_form) inserted before it; the
 * subtract keeps `instr`'s no-wrap flag on a signed type.  False,
 * nothing changed, when the target prices no form for x's lanes, or on
 * allocation failure, which leaves the context's error for the pass to
 * return (const folding, simplify_cfg, the legalization). */
static bool write_abs(anvil_ctx_t *ctx, anvil_instr_t *instr, anvil_value_t *x)
{
    anvil_type_t *type = x->type;
    bool lanes = type->kind == ANVIL_TYPE_VECTOR;
    anvil_type_t *element = lanes ? type->data.vector.element : type;
    unsigned cost;
    abs_form_t form = abs_form(ctx, type, &cost);
    if (form == ABS_NONE)
        return false;
    bool shift = form == ABS_SHIFT, compare = form == ABS_COMPARE, logical = form == ABS_LOGICAL, at_least = form == ABS_AT_LEAST;
    unsigned width = anvil_type_bit_width(element);
    anvil_value_t *sign_bit = at_least ? anvil_opt_make_const_int(ctx, element, (int64_t)anvil_opt_sign_bit(width)) : NULL;
    anvil_instr_t *bits = sign_bit ? anvil_opt_make_instr(ctx, ANVIL_OP_SPLAT, type, sign_bit, NULL, "abs.sign_bit") : NULL;
    /* A lane shift's one count fits any width: never a register pair. */
    anvil_type_t *count_type = lanes ? anvil_type_i32(ctx) : element;
    anvil_value_t *count = shift || logical ? anvil_opt_make_const_int(ctx, count_type, (int64_t)width - 1) : NULL;
    anvil_instr_t *zero = compare || logical ? anvil_opt_make_instr(ctx, ANVIL_OP_XOR, type, x, x, "abs.zero") : NULL;
    anvil_instr_t *high = logical && count ? anvil_opt_make_instr(ctx, ANVIL_OP_SHR, type, x, count, "abs.high") : NULL;
    anvil_instr_t *sign = shift ? (count ? anvil_opt_make_instr(ctx, ANVIL_OP_SAR, type, x, count, "sign") : NULL)
                        : compare ? (zero ? anvil_opt_make_instr(ctx, ANVIL_OP_CMP_LT, type, x, zero->result, "sign") : NULL)
                        : logical ? (zero && high ? anvil_opt_make_instr(ctx, ANVIL_OP_SUB, type, zero->result, high->result, "sign") : NULL)
                        : bits ? anvil_opt_make_instr(ctx, ANVIL_OP_CMP_UGE, type, x, bits->result, "sign") : NULL;
    anvil_instr_t *flipped = sign ? anvil_opt_make_instr(ctx, ANVIL_OP_XOR, type, x, sign->result, "flipped") : NULL;
    if (!flipped || !anvil_instr_reserve_operands(instr, 2))
        return false;
    if (zero)
        anvil_opt_insert_before(instr, zero);
    if (high)
        anvil_opt_insert_before(instr, high);
    if (bits)
        anvil_opt_insert_before(instr, bits);
    anvil_opt_insert_before(instr, sign);
    anvil_opt_insert_before(instr, flipped);
    /* A no-wrap ABS of a signed x: x ^ s is at most the largest value
     * and s is 0 or -1, so the subtract is exact. */
    instr->op = ANVIL_OP_SUB;
    instr->no_wrap = instr->no_wrap && anvil_type_is_signed(element);
    instr->operands[0] = flipped->result;
    instr->operands[1] = sign->result;
    instr->num_operands = 2;
    return true;
}

bool anvil_ir_legalize_operations(anvil_func_t *func)
{
    anvil_ctx_t *ctx = func->owner_ctx;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_ABS || instr->num_operands != 1)
                continue;
            anvil_type_t *type = instr->result->type;
            anvil_vector_shape_t shape = type->kind == ANVIL_TYPE_VECTOR ? ANVIL_VECTOR_SHAPE_LANES : ANVIL_VECTOR_SHAPE_SCALAR;
            if (anvil_vector_shape_cost(ctx, ANVIL_OP_ABS, type, shape) || write_abs(ctx, instr, instr->operands[0]))
                continue;
            /* An allocation failure has said so; otherwise the target prices neither the form nor the sequence. */
            if (anvil_ctx_get_last_error(ctx) == ANVIL_OK)
                anvil_set_error(ctx, ANVIL_ERR_CODEGEN, "the target prices neither an absolute value of this type nor its sign-mask sequence");
            return false;
        }
    }
    return true;
}

/* select(x < 0, -x, x) and its spellings (x <= 0, x > 0 and x >= 0 with
 * the arms the other way, 0 on either side of the signed compare, which
 * may test the value x sign-extends): the absolute value in place, where
 * the target prices it, otherwise written by write_abs.  At x = 0 both
 * arms agree; the most negative x gives itself either way. */
static bool select_abs(anvil_ctx_t *ctx, anvil_instr_t *instr)
{
    anvil_type_t *type = instr->result->type;
    const anvil_instr_t *compare = instr->operands[0]->kind == ANVIL_VAL_INSTR ? instr->operands[0]->data.instr : NULL;
    if (!compare || compare->num_operands != 2 ||
        (compare->op != ANVIL_OP_CMP_LT && compare->op != ANVIL_OP_CMP_LE && compare->op != ANVIL_OP_CMP_GT && compare->op != ANVIL_OP_CMP_GE))
        return false;
    bool zero_right = anvil_opt_is_int_constant(compare->operands[1], 0), zero_left = anvil_opt_is_int_constant(compare->operands[0], 0);
    if (zero_right == zero_left)
        return false;
    const anvil_value_t *tested = compare->operands[zero_right ? 0 : 1];
    bool below = compare->op == ANVIL_OP_CMP_LT || compare->op == ANVIL_OP_CMP_LE;
    /* Whether the compare holds where x is below zero. */
    bool negative = zero_right ? below : !below;
    anvil_value_t *x = instr->operands[negative ? 2 : 1], *negative_arm = instr->operands[negative ? 1 : 2];
    bool extends = x->kind == ANVIL_VAL_INSTR && x->data.instr->op == ANVIL_OP_SEXT && x->data.instr->operands[0] == tested;
    if (!anvil_types_equal(x->type, type) || (tested != x && !extends) || !negation_of(negative_arm, x))
        return false;
    /* A signed no-wrap negation keeps x from the most negative value: so
     * does the absolute value (write_abs keeps it on its subtract). */
    bool no_wrap = negative_arm->kind == ANVIL_VAL_INSTR && negative_arm->data.instr->no_wrap && anvil_type_is_signed(type);
    if (anvil_vector_shape_cost(ctx, ANVIL_OP_ABS, type, ANVIL_VECTOR_SHAPE_SCALAR)) {
        instr->op = ANVIL_OP_ABS;
        instr->no_wrap = no_wrap;
        instr->operands[0] = x;
        instr->num_operands = 1;
        return true;
    }
    bool was_no_wrap = instr->no_wrap;
    instr->no_wrap = no_wrap;
    if (write_abs(ctx, instr, x))
        return true;
    instr->no_wrap = was_no_wrap;
    return false;
}

/* Scalar integer selects on a boolean only, and minimum/maximum selects
 * (opt_utils.h). */
anvil_value_t *anvil_opt_fold_select(anvil_ctx_t *ctx, anvil_instr_t *instr, bool *changed)
{
    anvil_value_t *condition = instr->operands[0], *then = instr->operands[1], *otherwise = instr->operands[2];
    anvil_type_t *type = instr->result->type;
    if (then == otherwise)
        return then;
    if (condition->kind == ANVIL_VAL_CONST_INT)
        return condition->data.i ? then : otherwise;
    if (select_min_max(ctx, instr)) {
        *changed = true;
        return NULL;
    }
    if (!anvil_type_is_integer(type) || !condition->type || condition->type->kind != ANVIL_TYPE_I1)
        return NULL;
    /* A boolean result: select(c, true, false) is c. */
    if (type->kind == ANVIL_TYPE_I1)
        return anvil_opt_is_int_constant(then, 1) && anvil_opt_is_int_constant(otherwise, 0) ? condition : NULL;
    /* x != 0 ? e(x) : e(0) is e(x), e integer operations (a bit count of x
     * at zero is its width). */
    const anvil_instr_t *test = condition->kind == ANVIL_VAL_INSTR ? condition->data.instr : NULL;
    if (test && (test->op == ANVIL_OP_CMP_NE || test->op == ANVIL_OP_CMP_EQ) && test->num_operands == 2) {
        anvil_value_t *arm = test->op == ANVIL_OP_CMP_NE ? then : otherwise, *at_zero = test->op == ANVIL_OP_CMP_NE ? otherwise : then;
        for (int side = 0; side < 2 && at_zero->kind == ANVIL_VAL_CONST_INT; side++) {
            anvil_value_t *x = test->operands[side];
            anvil_value_t *value = anvil_opt_is_zero(test->operands[1 - side]) && anvil_type_is_integer(x->type) ? value_at_zero(ctx, arm, x, 6) : NULL;
            if (value && value->kind == ANVIL_VAL_CONST_INT && value->data.i == at_zero->data.i)
                return arm;
        }
    }
    /* select(c, 1, zext d) is zext(c | d), select(c, zext d, 0) zext(c & d),
     * d a boolean: C's `c || d` and `c && d` as values. */
    const anvil_instr_t *widened_arm = anvil_opt_is_int_constant(then, 1) ? defining_zext_of_bool(otherwise)
                                     : anvil_opt_is_int_constant(otherwise, 0) ? defining_zext_of_bool(then) : NULL;
    if (widened_arm) {
        bool either = anvil_opt_is_int_constant(then, 1);
        anvil_instr_t *combined = anvil_opt_make_binary(ctx, either ? ANVIL_OP_OR : ANVIL_OP_AND, condition->type, condition, widened_arm->operands[0],
                                                        "select.bool");
        anvil_instr_t *wide = combined ? anvil_opt_make_instr(ctx, ANVIL_OP_ZEXT, type, combined->result, NULL, "select.bit") : NULL;
        if (!wide)
            return NULL;
        anvil_opt_insert_before(instr, combined);
        anvil_opt_insert_before(instr, wide);
        return wide->result;
    }
    anvil_op_t extension = anvil_opt_is_int_constant(otherwise, 0) && anvil_opt_is_int_constant(then, 1) ? ANVIL_OP_ZEXT
                         : anvil_opt_is_int_constant(otherwise, 0) && anvil_opt_is_int_constant(then, -1) ? ANVIL_OP_SEXT : ANVIL_OP_NOP;
    anvil_value_t *base = NULL;
    anvil_op_t step = steps_by_one(then, ANVIL_OP_ADD, &base) && base == otherwise ? ANVIL_OP_ADD
                    : steps_by_one(then, ANVIL_OP_SUB, &base) && base == otherwise ? ANVIL_OP_SUB : ANVIL_OP_NOP;
    if (extension == ANVIL_OP_NOP && step == ANVIL_OP_NOP) {
        *changed = select_abs(ctx, instr) || *changed;
        return NULL;
    }
    anvil_instr_t *widened = anvil_opt_make_instr(ctx, extension == ANVIL_OP_NOP ? ANVIL_OP_ZEXT : extension, type, condition, NULL, "select.bit");
    if (!widened)
        return NULL;
    anvil_opt_insert_before(instr, widened);
    if (extension != ANVIL_OP_NOP)
        return widened->result;
    instr->op = step;
    instr->no_wrap = false;
    instr->num_operands = 2;
    instr->operands[0] = otherwise;
    instr->operands[1] = widened->result;
    *changed = true;
    return NULL;
}

/* The scalar of `want` an initializer holds at byte `offset`: through
 * array elements, struct fields and a union's member down to a constant of
 * that type (an integer of its size), or a string's byte.  NULL when the
 * load would read across scalars or reinterpret one. */
static anvil_value_t *initializer_scalar(anvil_ctx_t *ctx, anvil_value_t *init, uint64_t offset, anvil_type_t *want)
{
    anvil_type_t *type = init ? init->type : NULL;
    /* A string literal's bytes and its terminator, or the array it fills. */
    uint64_t size = type && init->kind == ANVIL_VAL_CONST_STRING && type->kind != ANVIL_TYPE_ARRAY ? strlen(init->data.str) + 1 : type ? type->size : 0;
    if (offset >= size)
        return NULL;
    switch (init->kind) {
    case ANVIL_VAL_CONST_ARRAY: {
        anvil_type_t *element = type->data.array.elem;
        uint64_t index = element && element->size ? offset / element->size : UINT64_MAX;
        return index < init->data.aggregate.num_elements ? initializer_scalar(ctx, init->data.aggregate.elements[index], offset % element->size, want)
                                                         : NULL;
    }
    case ANVIL_VAL_CONST_STRUCT:
        if (type->data.struc.is_union)
            return init->data.aggregate.num_elements ? initializer_scalar(ctx, init->data.aggregate.elements[0], offset, want) : NULL;
        for (size_t field = 0; field < type->data.struc.num_fields && field < init->data.aggregate.num_elements; field++) {
            size_t start = type->data.struc.offsets[field];
            if (offset >= start && offset - start < type->data.struc.fields[field]->size)
                return initializer_scalar(ctx, init->data.aggregate.elements[field], offset - start, want);
        }
        return NULL;
    case ANVIL_VAL_CONST_ZERO:
        return anvil_type_is_integer(want) && offset + want->size <= type->size ? anvil_opt_make_const_int(ctx, want, 0) : NULL;
    case ANVIL_VAL_CONST_STRING:
        if (!anvil_type_is_integer(want) || want->size != 1)
            return NULL;
        return anvil_opt_make_const_int(ctx, want, offset < strlen(init->data.str) ? (unsigned char)init->data.str[offset] : 0);
    default:
        if (offset)
            return NULL;
        if (anvil_types_equal(type, want))
            return init;
        if (init->kind == ANVIL_VAL_CONST_INT && anvil_type_is_integer(type) && anvil_type_is_integer(want) && type->size == want->size)
            return anvil_opt_make_const_int(ctx, want, init->data.i);
        return NULL;
    }
}

/* A load at a constant offset from a read-only global this module defines
 * (not weak or common: another definition could replace it), or from a
 * string literal: the value its initializer holds there. */
static anvil_value_t *fold_constant_load(anvil_ctx_t *ctx, const anvil_instr_t *instr)
{
    const anvil_value_t *root;
    int64_t offset;
    if (instr->memory_access.is_volatile || !anvil_memory_offset(instr->operands[0], &root, &offset) || offset < 0)
        return NULL;
    if (root->kind == ANVIL_VAL_CONST_STRING)
        return initializer_scalar(ctx, (anvil_value_t *)root, (uint64_t)offset, instr->result->type);
    if (root->kind != ANVIL_VAL_GLOBAL || !root->data.global.is_constant || root->data.global.is_declaration || !root->data.global.init ||
        root->data.global.linkage == ANVIL_LINK_WEAK || root->data.global.linkage == ANVIL_LINK_COMMON)
        return NULL;
    return initializer_scalar(ctx, root->data.global.init, (uint64_t)offset, instr->result->type);
}

/* The instruction after `instr` in `block`, once the index has the
 * operands folding gave `instr` and the instructions it inserted before
 * it: those after `*previous`, the last instruction the index had. */
static anvil_instr_t *fold_next(anvil_opt_uses_t *uses, anvil_block_t *block, anvil_instr_t *instr, anvil_instr_t **previous)
{
    anvil_instr_t *next = instr->next;
    anvil_instr_t *last = next ? next->prev : block->last;
    for (anvil_instr_t *added = last; added && added != *previous; added = added->prev)
        anvil_opt_uses_add_reader(uses, added);
    *previous = last;
    return next;
}

anvil_pass_result_t anvil_pass_const_fold(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    bool changed = false;
    anvil_opt_uses_t uses;
    anvil_opt_uses_build(&uses, func);

    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *previous = NULL;
        for (anvil_instr_t *instr = block->first; instr; instr = fold_next(&uses, block, instr, &previous)) {
            if (instr->op == ANVIL_OP_NOP) continue;
            if (anvil_opt_mem_op_empty(instr)) {
                if (!anvil_opt_erase_empty_mem_op(func, instr)) {
                    anvil_opt_uses_destroy(&uses);
                    return ANVIL_PASS_RUN_ERROR;
                }
                changed = true;
                continue;
            }
            if (!instr->result) continue;
            
            anvil_value_t *folded = NULL;

            /* A commutative operation keeps its constant on the right, where
             * the strength reductions and the targets' immediate forms look. */
            if (instr->num_operands == 2 && anvil_opt_commutative(instr->op) && instr->operands[0]->kind == ANVIL_VAL_CONST_INT &&
                instr->operands[1]->kind != ANVIL_VAL_CONST_INT) {
                anvil_value_t *constant = instr->operands[0];
                instr->operands[0] = instr->operands[1];
                instr->operands[1] = constant;
                changed = true;
            }
            if (fold_gep_chain(ctx, instr)) {
                changed = true;
                continue;
            }
            anvil_pass_result_t difference = ANVIL_PASS_RUN_UNCHANGED;
            if (instr->num_operands == 2 && (fold_constant_chain(ctx, instr, &folded) || fold_shift_chain(ctx, instr, &folded))) {
                changed = true;
            } else if ((difference = fold_masked_difference(ctx, instr)) != ANVIL_PASS_RUN_UNCHANGED) {
                if (difference == ANVIL_PASS_RUN_ERROR)
                    return ANVIL_PASS_RUN_ERROR;
                changed = true;
            }
            /* Binary operations */
            else if (instr->num_operands == 2) {
                anvil_value_t *lhs = instr->operands[0];
                anvil_value_t *rhs = instr->operands[1];
                
                switch (instr->op) {
                    case ANVIL_OP_ADD:
                    case ANVIL_OP_SUB:
                    case ANVIL_OP_MUL:
                    case ANVIL_OP_UMULH:
                    case ANVIL_OP_SMULH:
                    case ANVIL_OP_SDIV:
                    case ANVIL_OP_UDIV:
                    case ANVIL_OP_SMOD:
                    case ANVIL_OP_UMOD:
                    case ANVIL_OP_AND:
                    case ANVIL_OP_OR:
                    case ANVIL_OP_XOR:
                    case ANVIL_OP_SHL:
                    case ANVIL_OP_SHR:
                    case ANVIL_OP_SAR:
                    case ANVIL_OP_ROTL:
                    case ANVIL_OP_SMIN:
                    case ANVIL_OP_SMAX:
                    case ANVIL_OP_UMIN:
                    case ANVIL_OP_UMAX:
                        folded = try_fold_binop_int(ctx, instr->op, lhs, rhs, instr->result->type);
                        break;
                        
                    case ANVIL_OP_FADD:
                    case ANVIL_OP_FSUB:
                    case ANVIL_OP_FMUL:
                    case ANVIL_OP_FDIV:
                        folded = try_fold_binop_float(ctx, instr->op, lhs, rhs, instr->result->type);
                        break;

                    case ANVIL_OP_FCMP:
                        folded = try_fold_fcmp(ctx, instr->fcmp_pred, lhs, rhs);
                        if (!folded)
                            folded = fold_fcmp_never_negative(ctx, instr->fcmp_pred, lhs, rhs);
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
                    case ANVIL_OP_CMP_UGE:
                        folded = try_fold_cmp(ctx, instr->op, lhs, rhs);
                        if (!folded)
                            folded = fold_boolean_compare(ctx, instr);
                        if (!folded)
                            folded = fold_three_way_compare(ctx, instr);
                        break;
                        
                    default:
                        break;
                }
            }
            else if (instr->num_operands == 3 && instr->op == ANVIL_OP_SELECT) {
                folded = anvil_opt_fold_select(ctx, instr, &changed);
            }
            /* Unary operations */
            else if (instr->num_operands == 1) {
                anvil_value_t *val = instr->operands[0];
                
                switch (instr->op) {
                    case ANVIL_OP_NEG:
                        folded = try_fold_unop(ctx, instr->op, val, instr->result->type);
                        if (!folded && fold_negation(ctx, &uses, instr, &folded) && !folded)
                            changed = true;
                        break;
                    case ANVIL_OP_BSWAP:
                        folded = try_fold_unop(ctx, instr->op, val, instr->result->type);
                        if (!folded)
                            folded = byte_swap_undone(instr);
                        break;
                    case ANVIL_OP_ABS:
                    case ANVIL_OP_NOT:
                    case ANVIL_OP_CTPOP:
                    case ANVIL_OP_CTLZ:
                    case ANVIL_OP_CTTZ:
                    case ANVIL_OP_FNEG:
                    case ANVIL_OP_FABS:
                    case ANVIL_OP_FSQRT:
                        folded = try_fold_unop(ctx, instr->op, val, instr->result->type);
                        break;
                    case ANVIL_OP_TRUNC:
                    case ANVIL_OP_ZEXT:
                    case ANVIL_OP_SEXT:
                        folded = anvil_opt_fold_integer(ctx, instr, val, NULL);
                        if (!folded && fold_cast_chain(instr, &folded))
                            changed = true;
                        break;
                    case ANVIL_OP_SITOFP:
                    case ANVIL_OP_UITOFP:
                        folded = anvil_opt_is_const_int(val) ? try_fold_int_to_fp(ctx, instr->op, val, instr->result->type) : NULL;
                        break;
                    case ANVIL_OP_BITCAST:
                        folded = anvil_opt_fold_integer(ctx, instr, val, NULL);
                        if (!folded && fold_bitcast(instr, &folded))
                            changed = true;
                        break;
                    case ANVIL_OP_LOAD:
                        folded = fold_constant_load(ctx, instr);
                        break;
                        
                    default:
                        break;
                }
            }
            
            /* Replace uses if we folded something */
            if (folded) {
                anvil_opt_uses_replace(&uses, instr->result, folded);
                mark_dead(instr);
                changed = true;
            }
        }
    }
    anvil_opt_uses_destroy(&uses);
    
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
