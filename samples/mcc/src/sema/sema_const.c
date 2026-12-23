/*
 * MCC - target-width integer constant expression evaluation.
 *
 * Evaluation uses unsigned storage and explicit width normalization so host C
 * overflow is never used to model target arithmetic.  Signed overflow wraps
 * to the type's width, as clang and GCC fold it: a warning for an addition,
 * subtraction, multiplication or negation that overflows (with -fwrapv
 * too), for INT_MIN / -1 and INT_MIN % -1 (GCC's -Woverflow; clang is
 * silent), for a left shift that loses bits only without -fwrapv.  Division
 * by zero and shift counts out of range are errors.
 */

#include "sema_internal.h"

#include <limits.h>
#include <stdint.h>

static unsigned integer_bits(mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type) return 64;
    switch (type->kind) {
        case TYPE_BOOL:
        case TYPE_CHAR:
        case TYPE_SHORT:
        case TYPE_INT:
        case TYPE_ENUM:
        case TYPE_LONG:
        case TYPE_LONG_LONG:
            /* The target's width (the type table's layout). */
            return type->size >= 1 && type->size <= 8 ? (unsigned)type->size * 8 : 64;
        default: return 64;
    }
}

static bool integer_unsigned(mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    return type && (type->kind == TYPE_BOOL || type->is_unsigned);
}

static uint64_t width_mask(unsigned bits)
{
    return bits >= 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
}

static uint64_t normalize(uint64_t value, unsigned bits)
{
    return value & width_mask(bits);
}

static int64_t signed_value(uint64_t value, unsigned bits)
{
    value = normalize(value, bits);
    uint64_t sign = UINT64_C(1) << (bits - 1);
    if (!(value & sign)) return (int64_t)value;
    uint64_t magnitude = normalize(~value, bits) + 1;
    if (bits == 64 && magnitude == (UINT64_C(1) << 63)) return INT64_MIN;
    return -(int64_t)magnitude;
}

static bool signed_fits(int64_t value, unsigned bits)
{
    if (bits >= 64) return true;
    int64_t min = -(INT64_C(1) << (bits - 1));
    int64_t max = (INT64_C(1) << (bits - 1)) - 1;
    return value >= min && value <= max;
}

static int64_t signed_minimum(unsigned bits)
{
    return bits >= 64 ? INT64_MIN : -(INT64_C(1) << (bits - 1));
}

static void warn_overflow(const mcc_const_env_t *env, mcc_ast_node_t *expr, uint64_t wrapped, unsigned bits, mcc_type_t *type)
{
    mcc_warning_at(env->ctx, expr->location, "overflow in expression; result is %lld with type '%s'",
                   (long long)signed_value(wrapped, bits), mcc_type_to_string(type));
}

static uint64_t convert_integer(uint64_t value, mcc_type_t *from, unsigned target_bits)
{
    unsigned from_bits = integer_bits(from);
    value = normalize(value, from_bits);
    if (!integer_unsigned(from) && (value & (UINT64_C(1) << (from_bits - 1))))
        value = (uint64_t)signed_value(value, from_bits);
    return normalize(value, target_bits);
}

/* Whether `value` is representable in `type`. */
static bool type_holds(mcc_type_t *type, uint64_t value)
{
    size_t bits = mcc_type_sizeof(type) * 8;
    uint64_t max = bits >= 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
    if (!type->is_unsigned)
        max >>= 1;
    return value <= max;
}

/* C11 6.4.4.1p5: an integer constant has the first type of its list that
 * represents its value; the lists start at the suffix's type, and a
 * decimal constant without u skips the unsigned types.  None fits: the
 * widest unsigned type, as other compilers do (with a warning). */
mcc_type_t *sema_int_literal_type(mcc_type_context_t *types, const mcc_ast_node_t *lit, bool *fits)
{
    mcc_int_suffix_t suffix = lit->data.int_lit.suffix;
    bool u = suffix == INT_SUFFIX_U || suffix == INT_SUFFIX_UL || suffix == INT_SUFFIX_ULL;
    unsigned rank = suffix == INT_SUFFIX_LL || suffix == INT_SUFFIX_ULL ? 2 : suffix == INT_SUFFIX_L || suffix == INT_SUFFIX_UL ? 1 : 0;
    mcc_type_t *signed_types[] = {mcc_type_int(types), mcc_type_long(types), mcc_type_llong(types)};
    mcc_type_t *unsigned_types[] = {mcc_type_uint(types), mcc_type_ulong(types), mcc_type_ullong(types)};
    if (fits)
        *fits = true;
    /* A literal without a radix was built by the compiler: its suffix alone names its type. */
    if (!lit->data.int_lit.radix)
        return u ? unsigned_types[rank] : signed_types[rank];
    bool decimal = lit->data.int_lit.radix == 10;
    for (unsigned r = rank; r < 3; r++) {
        if (!u && type_holds(signed_types[r], lit->data.int_lit.value))
            return signed_types[r];
        if ((u || !decimal) && type_holds(unsigned_types[r], lit->data.int_lit.value))
            return unsigned_types[r];
    }
    if (fits)
        *fits = false;
    return unsigned_types[2];
}

mcc_type_t *sema_arith_binary_type(mcc_type_context_t *types, mcc_binop_t op, mcc_type_t *lhs, mcc_type_t *rhs)
{
    if (!lhs || !rhs) return NULL;
    if ((op >= BINOP_EQ && op <= BINOP_GE) || op == BINOP_AND || op == BINOP_OR) return mcc_type_int(types);
    if (op == BINOP_LSHIFT || op == BINOP_RSHIFT) return mcc_type_promote(types, lhs);
    return mcc_type_common(types, lhs, rhs);
}

mcc_type_t *sema_arith_unary_type(mcc_type_context_t *types, mcc_unop_t op, mcc_type_t *operand)
{
    switch (op) {
        case UNOP_NOT:
            return mcc_type_int(types);
        case UNOP_NEG:
        case UNOP_POS:
        case UNOP_BIT_NOT:
            return operand ? mcc_type_promote(types, operand) : NULL;
        default:
            return NULL;
    }
}

static mcc_type_t *usual_conversions(const mcc_const_env_t *env, mcc_type_t *lhs, mcc_type_t *rhs)
{
    lhs = mcc_type_through_typedefs(lhs);
    rhs = mcc_type_through_typedefs(rhs);
    if (!lhs || !rhs || !mcc_type_is_integer(lhs) || !mcc_type_is_integer(rhs)) return NULL;
    return mcc_type_common(env->types, lhs, rhs);
}

/* The enumerator an identifier names: the symbol semantic analysis resolved
 * (an inner scope's, which may hide a file-scope one), or at parse time the
 * one the scope in effect holds. */
static bool symbol_enumerator(const mcc_symbol_t *sym, int64_t *value)
{
    if (!sym || sym->kind != SYM_ENUM_CONST)
        return false;
    *value = sym->data.enum_value;
    return true;
}

static bool ident_enumerator(const mcc_const_env_t *env, mcc_ast_node_t *expr, int64_t *value)
{
    const mcc_symbol_t *sym = expr->data.ident_expr.symbol;
    return sym ? symbol_enumerator(sym, value) : env->enumerator(env->data, expr->data.ident_expr.name, value);
}

/* The type of a constant expression node: the one semantic analysis gave
 * it, or, at parse time, the one C gives it (C11 6.3.1, 6.5). */
static mcc_type_t *const_type(const mcc_const_env_t *env, mcc_ast_node_t *expr)
{
    if (!expr) return NULL;
    if (expr->type) return expr->type;
    switch (expr->kind) {
        case AST_INT_LIT:
            return sema_int_literal_type(env->types, expr, NULL);
        case AST_CHAR_LIT:
            return mcc_type_int(env->types);
        case AST_IDENT_EXPR: {
            int64_t ignored;
            return ident_enumerator(env, expr, &ignored) ? mcc_type_int(env->types) : NULL;
        }
        case AST_SIZEOF_EXPR:
        case AST_ALIGNOF_EXPR:
            return mcc_type_size_t(env->types);
        case AST_CAST_EXPR:
            return expr->data.cast_expr.target_type;
        case AST_UNARY_EXPR: {
            mcc_type_t *operand = mcc_type_through_typedefs(const_type(env, expr->data.unary_expr.operand));
            mcc_unop_t op = expr->data.unary_expr.op;
            return op == UNOP_NOT || (operand && mcc_type_is_integer(operand)) ? sema_arith_unary_type(env->types, op, operand) : NULL;
        }
        case AST_BINARY_EXPR: {
            mcc_type_t *lhs = mcc_type_through_typedefs(const_type(env, expr->data.binary_expr.lhs));
            mcc_type_t *rhs = mcc_type_through_typedefs(const_type(env, expr->data.binary_expr.rhs));
            if (!usual_conversions(env, lhs, rhs)) return NULL;
            return sema_arith_binary_type(env->types, expr->data.binary_expr.op, lhs, rhs);
        }
        case AST_TERNARY_EXPR:
            return usual_conversions(env, const_type(env, expr->data.ternary_expr.then_expr), const_type(env, expr->data.ternary_expr.else_expr));
        case AST_COMMA_EXPR:
            return const_type(env, expr->data.comma_expr.right);
        default:
            return NULL;
    }
}

static bool eval_const_bits(const mcc_const_env_t *env, mcc_ast_node_t *expr,
                            uint64_t *result);

/* Whether sizeof or _Alignof `expr` of `type` is a constant: never for a
 * VLA, and at parse time (no type yet) only for a type already complete. */
static bool layout_known(mcc_ast_node_t *expr, mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type || (mcc_type_is_array(type) && type->data.array.is_vla)) return false;
    return expr->type || mcc_type_is_complete(type);
}

static bool record_member_offset(mcc_type_t *record, const char *name,
                                 size_t *offset)
{
    record = mcc_type_through_typedefs(record);
    if (!record || !name || !offset || !mcc_type_is_record(record))
        return false;
    for (mcc_struct_field_t *field = record->data.record.fields;
         field; field = field->next) {
        if (field->name && strcmp(field->name, name) == 0) {
            *offset = field->offset;
            return true;
        }
        if (!field->name && field->type && mcc_type_is_record(field->type)) {
            size_t inner;
            if (record_member_offset(field->type, name, &inner)) {
                if (inner > SIZE_MAX - field->offset) return false;
                *offset = field->offset + inner;
                return true;
            }
        }
    }
    return false;
}

static bool eval_null_pointer(const mcc_const_env_t *env, mcc_ast_node_t *expr,
                              uint64_t *result)
{
    if (!expr || !result) return false;
    if (expr->kind == AST_NULL_PTR) {
        *result = 0;
        return true;
    }
    if (expr->kind != AST_CAST_EXPR) return false;
    mcc_type_t *target = mcc_type_through_typedefs(expr->data.cast_expr.target_type);
    if (!target || !mcc_type_is_pointer(target)) return false;
    uint64_t value;
    if (!eval_const_bits(env, expr->data.cast_expr.expr, &value) || value != 0)
        return false;
    *result = 0;
    return true;
}

/* Recognize the null-based address expression used by the standard offsetof
 * macro.  This is deliberately narrow: arbitrary object addresses are not
 * integer constant expressions. Nested member designators and promoted
 * anonymous records compose their exact frontend-computed offsets. */
static bool eval_offset_address(const mcc_const_env_t *env, mcc_ast_node_t *expr,
                                uint64_t *result)
{
    if (!expr || expr->kind != AST_MEMBER_EXPR || !result) return false;
    mcc_ast_node_t *object = expr->data.member_expr.object;
    mcc_type_t *record = mcc_type_through_typedefs(object ? object->type : NULL);
    uint64_t base;
    if (expr->data.member_expr.is_arrow) {
        if (!record || !mcc_type_is_pointer(record) ||
            !eval_null_pointer(env, object, &base)) return false;
        record = mcc_type_through_typedefs(record->data.pointer.pointee);
    } else {
        if (!eval_offset_address(env, object, &base)) return false;
    }
    size_t field_offset;
    if (!record_member_offset(record, expr->data.member_expr.member,
                              &field_offset) ||
        (uint64_t)field_offset > UINT64_MAX - base) return false;
    *result = base + (uint64_t)field_offset;
    return true;
}

static bool eval_binary(const mcc_const_env_t *env, mcc_ast_node_t *expr,
                        uint64_t *result)
{
    mcc_binop_t op = expr->data.binary_expr.op;
    uint64_t lhs_raw;
    if (!eval_const_bits(env, expr->data.binary_expr.lhs, &lhs_raw))
        return false;

    /* Preserve C's short-circuit semantics. The unselected operand is not
     * evaluated and therefore must not trigger diagnostics such as division
     * by zero in `0 && (1 / 0)` or `1 || (1 / 0)`. */
    if (op == BINOP_AND || op == BINOP_OR) {
        if ((op == BINOP_AND && !lhs_raw) ||
            (op == BINOP_OR && lhs_raw)) {
            *result = op == BINOP_OR;
            return true;
        }
        uint64_t rhs_raw;
        if (!eval_const_bits(env, expr->data.binary_expr.rhs, &rhs_raw))
            return false;
        *result = !!rhs_raw;
        return true;
    }

    uint64_t rhs_raw;
    if (!eval_const_bits(env, expr->data.binary_expr.rhs, &rhs_raw))
        return false;

    bool comparison = op >= BINOP_EQ && op <= BINOP_GE;
    mcc_type_t *op_type = comparison
        ? usual_conversions(env, const_type(env, expr->data.binary_expr.lhs), const_type(env, expr->data.binary_expr.rhs))
        : const_type(env, expr);
    if (!op_type || !mcc_type_is_integer(op_type)) return false;
    unsigned bits = integer_bits(op_type);
    bool is_unsigned = integer_unsigned(op_type);
    uint64_t lhs = convert_integer(lhs_raw,
        const_type(env, expr->data.binary_expr.lhs), bits);
    uint64_t rhs = convert_integer(rhs_raw,
        const_type(env, expr->data.binary_expr.rhs), bits);
    int64_t slhs = signed_value(lhs, bits);
    int64_t srhs = signed_value(rhs, bits);

    if (comparison) {
        switch (op) {
            case BINOP_EQ: *result = lhs == rhs; return true;
            case BINOP_NE: *result = lhs != rhs; return true;
            case BINOP_LT: *result = is_unsigned ? lhs < rhs : slhs < srhs; return true;
            case BINOP_GT: *result = is_unsigned ? lhs > rhs : slhs > srhs; return true;
            case BINOP_LE: *result = is_unsigned ? lhs <= rhs : slhs <= srhs; return true;
            case BINOP_GE: *result = is_unsigned ? lhs >= rhs : slhs >= srhs; return true;
            default: return false;
        }
    }

    /* Unsigned arithmetic gives the wrapped result of either signedness. */
    uint64_t raw = 0;
    int64_t exact = 0;
    bool overflow = false;
    switch (op) {
        case BINOP_ADD:
            raw = lhs + rhs;
            overflow = __builtin_add_overflow(slhs, srhs, &exact) || !signed_fits(exact, bits);
            break;
        case BINOP_SUB:
            raw = lhs - rhs;
            overflow = __builtin_sub_overflow(slhs, srhs, &exact) || !signed_fits(exact, bits);
            break;
        case BINOP_MUL:
            raw = lhs * rhs;
            overflow = __builtin_mul_overflow(slhs, srhs, &exact) || !signed_fits(exact, bits);
            break;
        case BINOP_DIV:
        case BINOP_MOD:
            if (rhs == 0) {
                if (env->report_errors)
                    mcc_error_at(env->ctx, expr->location, "division by zero in constant expression");
                return false;
            }
            if (is_unsigned)
                raw = op == BINOP_DIV ? lhs / rhs : lhs % rhs;
            else if (slhs == signed_minimum(bits) && srhs == -1) {
                raw = op == BINOP_DIV ? lhs : 0;
                overflow = true;
            }
            else
                raw = (uint64_t)(op == BINOP_DIV ? slhs / srhs : slhs % srhs);
            break;
        case BINOP_LSHIFT:
        case BINOP_RSHIFT: {
            /* The count keeps its own type (C11 6.5.7): a negative one,
             * sign-extended, is out of range too. */
            uint64_t count = convert_integer(rhs_raw, const_type(env, expr->data.binary_expr.rhs), 64);
            if (count >= bits) {
                if (env->report_errors)
                    mcc_error_at(env->ctx, expr->location, "shift count out of range in constant expression");
                return false;
            }
            unsigned amount = (unsigned)count;
            if (op == BINOP_RSHIFT) {
                raw = is_unsigned ? lhs >> amount
                                  : (uint64_t)(slhs >> amount);
                break;
            }
            raw = lhs << amount;
            /* A shift into the sign bit is not reported; one that loses
             * set bits of a nonnegative value is, unless it wraps. */
            if (!is_unsigned && slhs > 0 && !env->ctx->options.wrapv) {
                unsigned length = 64 - (unsigned)__builtin_clzll(lhs);
                if (length + amount > bits)
                    mcc_warning_at(env->ctx, expr->location, "signed shift result requires %u bits to represent, but '%s' only has %u bits",
                                   length + amount + 1, mcc_type_to_string(op_type), bits);
            }
            break;
        }
        case BINOP_BIT_AND: raw = lhs & rhs; break;
        case BINOP_BIT_OR:  raw = lhs | rhs; break;
        case BINOP_BIT_XOR: raw = lhs ^ rhs; break;
        default: return false;
    }
    *result = normalize(raw, bits);
    if (overflow && !is_unsigned)
        warn_overflow(env, expr, *result, bits, op_type);
    return true;
}

static bool eval_const_bits(const mcc_const_env_t *env, mcc_ast_node_t *expr,
                            uint64_t *result)
{
    if (!expr || !result) return false;
    switch (expr->kind) {
        case AST_INT_LIT:
            *result = normalize(expr->data.int_lit.value,
                                integer_bits(const_type(env, expr)));
            return true;
        case AST_CHAR_LIT:
            *result = normalize((uint64_t)(int64_t)expr->data.char_lit.value,
                                integer_bits(const_type(env, expr)));
            return true;
        case AST_BINARY_EXPR:
            return eval_binary(env, expr, result);
        case AST_UNARY_EXPR: {
            uint64_t raw;
            if (expr->data.unary_expr.op == UNOP_ADDR) {
                if (!eval_offset_address(env,
                        expr->data.unary_expr.operand, &raw)) return false;
                *result = normalize(raw, integer_bits(const_type(env, expr)));
                return true;
            }
            mcc_ast_node_t *operand = expr->data.unary_expr.operand;
            if (!eval_const_bits(env, operand, &raw))
                return false;
            unsigned bits = integer_bits(const_type(env, expr));
            /* `raw` has the operand's width: ! tests it there, the others
             * work on its promoted value. */
            if (expr->data.unary_expr.op == UNOP_NOT)
                raw = !raw;
            else
                raw = convert_integer(raw, const_type(env, operand), bits);
            switch (expr->data.unary_expr.op) {
                case UNOP_POS:
                case UNOP_NOT: break;
                case UNOP_BIT_NOT: raw = ~raw; break;
                case UNOP_NEG:
                    if (!integer_unsigned(const_type(env, expr)) &&
                        signed_value(raw, bits) == signed_minimum(bits))
                        warn_overflow(env, expr, raw, bits, const_type(env, expr));
                    raw = UINT64_C(0) - raw;
                    break;
                default: return false;
            }
            *result = normalize(raw, bits);
            return true;
        }
        case AST_TERNARY_EXPR: {
            uint64_t cond;
            if (!eval_const_bits(env, expr->data.ternary_expr.cond, &cond))
                return false;
            mcc_ast_node_t *chosen = cond ? expr->data.ternary_expr.then_expr : expr->data.ternary_expr.else_expr;
            if (!eval_const_bits(env, chosen, result))
                return false;
            mcc_type_t *type = mcc_type_through_typedefs(const_type(env, expr));
            if (type && mcc_type_is_integer(type))
                *result = convert_integer(*result, const_type(env, chosen), integer_bits(type));
            return true;
        }
        case AST_CAST_EXPR: {
            uint64_t raw;
            if (!eval_const_bits(env, expr->data.cast_expr.expr, &raw))
                return false;
            mcc_type_t *target = mcc_type_through_typedefs(expr->data.cast_expr.target_type);
            if (!target || !mcc_type_is_integer(target)) return false;
            if (target->kind == TYPE_BOOL) raw = !!raw;
            *result = convert_integer(raw,
                const_type(env, expr->data.cast_expr.expr), integer_bits(target));
            return true;
        }
        case AST_SIZEOF_EXPR: {
            mcc_type_t *type = expr->data.sizeof_expr.type_arg;
            if (!type && expr->data.sizeof_expr.expr_arg)
                type = const_type(env, expr->data.sizeof_expr.expr_arg);
            if (!layout_known(expr, type)) return false;
            *result = mcc_type_sizeof(type);
            return true;
        }
        case AST_ALIGNOF_EXPR: {
            mcc_type_t *type = expr->data.alignof_expr.type_arg;
            if (!type && expr->data.alignof_expr.expr_arg)
                type = const_type(env, expr->data.alignof_expr.expr_arg);
            if (!layout_known(expr, type)) return false;
            *result = mcc_type_alignof(type);
            return true;
        }
        case AST_IDENT_EXPR: {
            int64_t value;
            if (!ident_enumerator(env, expr, &value))
                return false;
            *result = normalize((uint64_t)value, integer_bits(const_type(env, expr)));
            return true;
        }
        case AST_COMMA_EXPR: {
            uint64_t ignored;
            if (!eval_const_bits(env, expr->data.comma_expr.left, &ignored))
                return false;
            return eval_const_bits(env, expr->data.comma_expr.right, result);
        }
        default:
            return false;
    }
}

bool mcc_eval_int_constant(const mcc_const_env_t *env, mcc_ast_node_t *expr, int64_t *result)
{
    uint64_t raw;
    if (!env || !result || !eval_const_bits(env, expr, &raw)) return false;
    *result = signed_value(raw, integer_bits(const_type(env, expr)));
    return true;
}

bool mcc_symtab_enumerator(void *symtab, const char *name, int64_t *value)
{
    return symbol_enumerator(mcc_symtab_lookup(symtab, name), value);
}

bool sema_eval_const_expr(mcc_sema_t *sema, mcc_ast_node_t *expr, int64_t *result)
{
    if (!sema) return false;
    mcc_const_env_t env = {sema->ctx, sema->types, mcc_symtab_enumerator, sema->symtab, true};
    return mcc_eval_int_constant(&env, expr, result);
}
