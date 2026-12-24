/*
 * MCC - Micro C Compiler
 * Semantic Analysis - Expression Analysis
 * 
 * This file handles type checking and semantic analysis of expressions.
 */

#include "sema_internal.h"
#include "builtins.h"
#include <string.h>

/* ============================================================
 * Literal Analysis
 * ============================================================ */

/* Whether `value` is representable in `type`. */
static bool int_lit_fits(uint64_t value, mcc_type_t *type)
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
static mcc_type_t *int_lit_type_for_value(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_int_suffix_t suffix = expr->data.int_lit.suffix;
    bool decimal = expr->data.int_lit.radix == 10;
    bool u = suffix == INT_SUFFIX_U || suffix == INT_SUFFIX_UL || suffix == INT_SUFFIX_ULL;
    unsigned rank = suffix == INT_SUFFIX_LL || suffix == INT_SUFFIX_ULL ? 2 : suffix == INT_SUFFIX_L || suffix == INT_SUFFIX_UL ? 1 : 0;
    mcc_type_t *signed_types[] = {mcc_type_int(sema->types), mcc_type_long(sema->types), mcc_type_llong(sema->types)};
    mcc_type_t *unsigned_types[] = {mcc_type_uint(sema->types), mcc_type_ulong(sema->types), mcc_type_ullong(sema->types)};
    for (unsigned r = rank; r < 3; r++) {
        if (!u && int_lit_fits(expr->data.int_lit.value, signed_types[r]))
            return signed_types[r];
        if ((u || !decimal) && int_lit_fits(expr->data.int_lit.value, unsigned_types[r]))
            return unsigned_types[r];
    }
    mcc_warning_at(sema->ctx, expr->location, "integer constant is too large for its type");
    return unsigned_types[2];
}

static mcc_type_t *analyze_int_lit(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *type;
    if (expr->data.int_lit.radix) {
        type = int_lit_type_for_value(sema, expr);
        if ((expr->data.int_lit.suffix == INT_SUFFIX_LL || expr->data.int_lit.suffix == INT_SUFFIX_ULL) && !sema_has_long_long(sema))
            mcc_warning_at(sema->ctx, expr->location, "long long is a C99 extension");
        expr->type = type;
        return type;
    }
    switch (expr->data.int_lit.suffix) {
        case INT_SUFFIX_U:
            type = mcc_type_uint(sema->types);
            break;
        case INT_SUFFIX_L:
            type = mcc_type_long(sema->types);
            break;
        case INT_SUFFIX_UL:
            type = mcc_type_ulong(sema->types);
            break;
        case INT_SUFFIX_LL:
            if (!sema_has_long_long(sema)) {
                mcc_warning_at(sema->ctx, expr->location,
                               "long long is a C99 extension");
            }
            type = mcc_type_llong(sema->types);
            break;
        case INT_SUFFIX_ULL:
            if (!sema_has_long_long(sema)) {
                mcc_warning_at(sema->ctx, expr->location,
                               "unsigned long long is a C99 extension");
            }
            type = mcc_type_ullong(sema->types);
            break;
        default:
            type = mcc_type_int(sema->types);
            break;
    }
    expr->type = type;
    return type;
}

static mcc_type_t *analyze_float_lit(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *type;
    switch (expr->data.float_lit.suffix) {
        case FLOAT_SUFFIX_F:
            type = mcc_type_float(sema->types);
            break;
        case FLOAT_SUFFIX_L:
            mcc_error_at(sema->ctx, expr->location,
                         "long double literals are not implemented by MCC");
            return NULL;
        default:
            type = mcc_type_double(sema->types);
            break;
    }
    expr->type = type;
    return type;
}

static mcc_type_t *analyze_char_lit(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    /* Character literals have type int in C */
    expr->type = mcc_type_int(sema->types);
    return expr->type;
}

static mcc_type_t *analyze_string_lit(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    /* String literal is array of char, decays to pointer */
    expr->type = mcc_type_pointer(sema->types, mcc_type_char(sema->types));
    return expr->type;
}

/* ============================================================
 * Identifier Analysis
 * ============================================================ */

static mcc_type_t *analyze_ident_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    const char *name = expr->data.ident_expr.name;
    
    /* C99: __func__ predefined identifier */
    if (strcmp(name, "__func__") == 0) {
        if (!sema_has_feature(sema, MCC_FEAT_FUNC_NAME)) {
            mcc_warning_at(sema->ctx, expr->location,
                           "__func__ is a C99 feature");
        }
        /* __func__ is equivalent to a static const char array */
        /* containing the function name, decays to const char*.
         * Never mutate the shared 'char' singleton; use
         * mcc_type_qualified to get a fresh const-qualified copy. */
        mcc_type_t *char_type = mcc_type_char(sema->types);
        mcc_type_t *const_char = mcc_type_qualified(sema->types, char_type, QUAL_CONST);
        expr->type = mcc_type_pointer(sema->types, const_char);
        expr->data.ident_expr.is_func_name = true;
        return expr->type;
    }
    
    mcc_symbol_t *sym = mcc_symtab_lookup(sema->symtab, name);
    const mcc_bit_builtin_t *builtin = sym ? NULL : mcc_bit_builtin_find(name);
    mcc_memory_routine_t memory_builtin = sym ? MCC_MEMORY_NONE : mcc_memory_routine_find(name, true);
    if (builtin || memory_builtin != MCC_MEMORY_NONE) {
        mcc_type_t *func_type = builtin ? mcc_bit_builtin_function_type(sema->ctx, sema->types, builtin)
                                        : mcc_memory_routine_function_type(sema->ctx, sema->types, memory_builtin);
        sym = func_type ? mcc_symtab_define(sema->symtab, name, SYM_FUNC, func_type, expr->location) : NULL;
        if (!sym)
            return NULL;
    } else if (!sym) {
        /* C89 declares an undeclared identifier that is called as a
         * function returning int (C89 3.3.2.2); any other use is an error. */
        if (sema_has_implicit_func_decl(sema) && expr == sema->callee) {
            mcc_warning_at(sema->ctx, expr->location,
                           "implicit declaration of function '%s'",
                           name);
            /* Create implicit declaration: int name() */
            mcc_type_t *func_type = mcc_type_function(sema->types,
                mcc_type_int(sema->types), NULL, 0, false);
            if (func_type)
                func_type->data.function.is_oldstyle = true;
            sym = mcc_symtab_define(sema->symtab, name,
                                    SYM_FUNC, func_type, expr->location);
        } else {
            mcc_error_at(sema->ctx, expr->location,
                         SEMA_ERR_UNDECLARED_IDENT, name);
            return NULL;
        }
    }
    if (sym->kind == SYM_FUNC && (mcc_bit_builtin_find(name) || mcc_memory_routine_find(name, true) != MCC_MEMORY_NONE) && expr != sema->callee) {
        mcc_error_at(sema->ctx, expr->location, "'%s' can only be called", name);
        return NULL;
    }
    expr->data.ident_expr.symbol = sym;
    sym->is_used = true;
    expr->type = sym->type;
    return expr->type;
}

/* ============================================================
 * Binary Expression Analysis
 * ============================================================ */

/* Whether `type`, an operand of an additive operator or of an increment
 * or decrement, may take part in pointer arithmetic: not a function nor a
 * pointer to one, whose step is no object's size (C11 6.5.6p2); reported
 * otherwise. */
static bool sema_check_arithmetic_operand(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t loc)
{
    type = mcc_type_through_typedefs(type);
    mcc_type_t *pointee = type && type->kind == TYPE_POINTER ? mcc_type_through_typedefs(type->data.pointer.pointee) : NULL;
    if (!type || (type->kind != TYPE_FUNCTION && !(pointee && pointee->kind == TYPE_FUNCTION)))
        return true;
    mcc_error_at(sema->ctx, loc, "arithmetic on %s '%s'", type->kind == TYPE_FUNCTION ? "a function of type" : "a pointer to the function type",
                 mcc_type_to_string(type->kind == TYPE_FUNCTION ? type : pointee));
    return false;
}

mcc_type_t *sema_analyze_binary_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *lhs_type = sema_analyze_expr(sema, expr->data.binary_expr.lhs);
    mcc_type_t *rhs_type = sema_analyze_expr(sema, expr->data.binary_expr.rhs);
    
    if (!lhs_type || !rhs_type) return NULL;
    
    mcc_binop_t op = expr->data.binary_expr.op;
    
    /* Assignment operators */
    if (op >= BINOP_ASSIGN && op <= BINOP_RSHIFT_ASSIGN) {
        if (!sema_check_lvalue(sema, expr->data.binary_expr.lhs, expr->location)) {
            return NULL;
        }
        if ((op == BINOP_ADD_ASSIGN || op == BINOP_SUB_ASSIGN) && !sema_check_arithmetic_operand(sema, lhs_type, expr->location))
            return NULL;
        sema_check_assignment_compat(sema, lhs_type, rhs_type, expr->location);
        expr->type = lhs_type;
        return expr->type;
    }
    
    /* Comparison operators return int */
    if (op >= BINOP_EQ && op <= BINOP_GE) {
        expr->type = mcc_type_int(sema->types);
        return expr->type;
    }
    
    /* Logical operators return int */
    if (op == BINOP_AND || op == BINOP_OR) {
        if (!sema_check_scalar(sema, lhs_type, expr->location, "logical operand") ||
            !sema_check_scalar(sema, rhs_type, expr->location, "logical operand")) {
            return NULL;
        }
        expr->type = mcc_type_int(sema->types);
        return expr->type;
    }
    
    /* Array operands of additive operators decay to pointers (6.3.2.1p3). */
    if (op == BINOP_ADD || op == BINOP_SUB) {
        if (!sema_check_arithmetic_operand(sema, lhs_type, expr->location) || !sema_check_arithmetic_operand(sema, rhs_type, expr->location))
            return NULL;
        if (mcc_type_is_array(lhs_type)) lhs_type = mcc_type_decay(sema->types, lhs_type);
        if (mcc_type_is_array(rhs_type)) rhs_type = mcc_type_decay(sema->types, rhs_type);
    }

    /* Pointer arithmetic */
    if (mcc_type_is_pointer(lhs_type) && mcc_type_is_integer(rhs_type)) {
        if (op == BINOP_ADD || op == BINOP_SUB) {
            expr->type = lhs_type;
            return expr->type;
        }
    }
    if (mcc_type_is_integer(lhs_type) && mcc_type_is_pointer(rhs_type)) {
        if (op == BINOP_ADD) {
            expr->type = rhs_type;
            return expr->type;
        }
    }
    
    /* Pointer subtraction */
    if (mcc_type_is_pointer(lhs_type) && mcc_type_is_pointer(rhs_type)) {
        if (op == BINOP_SUB) {
            expr->type = mcc_type_ptrdiff_t(sema->types);
            return expr->type;
        }
    }
    
    /* Bitwise operators require integer types */
    if (op == BINOP_BIT_AND || op == BINOP_BIT_OR || op == BINOP_BIT_XOR ||
        op == BINOP_LSHIFT || op == BINOP_RSHIFT) {
        if (!sema_check_integer(sema, lhs_type, expr->location, "bitwise operand") ||
            !sema_check_integer(sema, rhs_type, expr->location, "bitwise operand")) {
            return NULL;
        }
    }
    
    /* A shift has the promoted type of its left operand (C11 6.5.7p3); the
     * others take the usual arithmetic conversions. */
    if (op == BINOP_LSHIFT || op == BINOP_RSHIFT)
        expr->type = sema_apply_integer_promotions(sema, lhs_type);
    else
        expr->type = sema_apply_usual_conversions(sema, lhs_type, rhs_type);
    return expr->type;
}

/* ============================================================
 * Unary Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_unary_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *operand_type = sema_analyze_expr(sema, expr->data.unary_expr.operand);
    if (!operand_type) return NULL;
    
    switch (expr->data.unary_expr.op) {
        case UNOP_NEG:
        case UNOP_POS:
            expr->type = sema_apply_integer_promotions(sema, operand_type);
            break;
            
        case UNOP_NOT:
            if (!sema_check_scalar(sema, operand_type, expr->location, "logical operand")) {
                return NULL;
            }
            expr->type = mcc_type_int(sema->types);
            break;
            
        case UNOP_BIT_NOT:
            if (!sema_check_integer(sema, operand_type, expr->location, "bitwise operand")) {
                return NULL;
            }
            expr->type = sema_apply_integer_promotions(sema, operand_type);
            break;
            
        case UNOP_DEREF:
            /* A function designator operand is its function's address (C11 6.3.2.1p4). */
            operand_type = sema_apply_function_decay(sema, mcc_type_through_typedefs(operand_type));
            if (!sema_check_pointer(sema, operand_type, expr->location, "dereference")) {
                return NULL;
            }
            expr->type = operand_type->data.pointer.pointee;
            break;
            
        case UNOP_ADDR:
            if (sema_is_bitfield(expr->data.unary_expr.operand)) {
                mcc_error_at(sema->ctx, expr->location, "cannot take the address of a bit-field");
                return NULL;
            }
            if (!sema_check_lvalue(sema, expr->data.unary_expr.operand, expr->location)) {
                mcc_warning_at(sema->ctx, expr->location,
                               "taking address of non-lvalue");
            }
            expr->type = mcc_type_pointer(sema->types, operand_type);
            break;
            
        case UNOP_PRE_INC:
        case UNOP_PRE_DEC:
        case UNOP_POST_INC:
        case UNOP_POST_DEC:
            if (!sema_check_lvalue(sema, expr->data.unary_expr.operand, expr->location) ||
                !sema_check_arithmetic_operand(sema, operand_type, expr->location)) {
                return NULL;
            }
            /* A prefix one is the bit-field after the assignment, as an
             * assignment is (its promotion follows the width); a postfix
             * one is the value before, of the declared type (Clang's
             * rule). */
            expr->type = expr->data.unary_expr.op == UNOP_POST_INC || expr->data.unary_expr.op == UNOP_POST_DEC
                ? mcc_type_unbitfield(sema->types, operand_type) : operand_type;
            break;
            
        default:
            expr->type = operand_type;
            break;
    }
    return expr->type;
}

/* ============================================================
 * Ternary Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_ternary_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *cond_type = sema_analyze_expr(sema, expr->data.ternary_expr.cond);
    mcc_type_t *then_type = sema_analyze_expr(sema, expr->data.ternary_expr.then_expr);
    mcc_type_t *else_type = sema_analyze_expr(sema, expr->data.ternary_expr.else_expr);
    
    if (!cond_type || !then_type || !else_type) return NULL;
    
    if (!sema_check_scalar(sema, cond_type, expr->location, "condition")) {
        return NULL;
    }
    
    if (mcc_type_is_record(then_type) || mcc_type_is_record(else_type))
    {
        if (!mcc_type_is_compatible(then_type, else_type))
        {
            mcc_error_at(sema->ctx, expr->location, "conditional aggregate operands must have compatible types");
            return NULL;
        }

        /* The result is held in a temporary on the stack. */
        sema_check_object_alignment(sema, then_type, 0, true, "a conditional's result", expr->location);
        expr->type = then_type;
    }
    else
    {
        expr->type = sema_apply_usual_conversions(sema, then_type, else_type);
    }
    return expr->type;
}

/* ============================================================
 * Call Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_call_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    sema->callee = expr->data.call_expr.func;
    mcc_type_t *func_type = sema_analyze_expr(sema, expr->data.call_expr.func);
    sema->callee = NULL;
    if (!func_type) return NULL;
    
    /* Handle pointer to function */
    func_type = sema_apply_function_decay(sema, func_type);
    if (mcc_type_is_pointer(func_type)) {
        func_type = func_type->data.pointer.pointee;
    }
    
    if (!sema_check_function(sema, func_type, expr->location)) {
        return NULL;
    }
    
    /* An unprototyped function takes any arguments, each after the default
     * argument promotions (C11 6.5.2.2p6). */
    int expected = func_type->data.function.num_params;
    int actual = (int)expr->data.call_expr.num_args;
    bool prototyped = !func_type->data.function.is_oldstyle;

    if (prototyped && !func_type->data.function.is_variadic && actual != expected) {
        mcc_error_at(sema->ctx, expr->location,
                     SEMA_ERR_ARG_COUNT, expected, actual);
    } else if (prototyped && func_type->data.function.is_variadic && actual < expected) {
        mcc_error_at(sema->ctx, expr->location,
                     SEMA_ERR_ARG_COUNT_VARIADIC, expected, actual);
    }
    
    /* An argument is a value of a complete object type (C11 6.5.2.2p4). */
    for (size_t i = 0; i < expr->data.call_expr.num_args; i++) {
        mcc_ast_node_t *argument = expr->data.call_expr.args[i];
        mcc_type_t *type = sema_analyze_expr(sema, argument);
        type = type ? mcc_type_decay(sema->types, mcc_type_through_typedefs(type)) : NULL;
        if (type && !sema_check_complete_type(sema, type, argument->location))
            mcc_error_at(sema->ctx, argument->location, "argument %zu has incomplete type '%s'", i + 1, mcc_type_to_string(type));
    }
    
    expr->type = func_type->data.function.return_type;
    return expr->type;
}

/* ============================================================
 * Subscript Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_subscript_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *array_type = sema_analyze_expr(sema, expr->data.subscript_expr.array);
    mcc_type_t *index_type = sema_analyze_expr(sema, expr->data.subscript_expr.index);
    
    if (!array_type || !index_type) return NULL;
    
    /* Array decays to pointer */
    array_type = sema_apply_array_decay(sema, array_type);
    
    if (!mcc_type_is_pointer(array_type)) {
        mcc_error_at(sema->ctx, expr->location, SEMA_ERR_NOT_ARRAY_OR_PTR);
        return NULL;
    }
    
    if (!mcc_type_is_integer(index_type)) {
        mcc_error_at(sema->ctx, expr->location,
                     "array subscript is not an integer");
    }
    
    expr->type = array_type->data.pointer.pointee;
    return expr->type;
}

/* ============================================================
 * Member Expression Analysis
 * ============================================================ */

static size_t count_promoted_members(mcc_type_t *type, const char *name)
{
    if (!type || !mcc_type_is_record(type)) return 0;

    size_t count = 0;
    for (mcc_struct_field_t *field = type->data.record.fields;
         field; field = field->next) {
        if (field->name) {
            if (strcmp(field->name, name) == 0) count++;
        } else if (field->type && mcc_type_is_record(field->type)) {
            count += count_promoted_members(field->type, name);
        }
    }
    return count;
}

mcc_type_t *sema_analyze_member_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *obj_type = sema_analyze_expr(sema, expr->data.member_expr.object);
    if (!obj_type) return NULL;
    
    /* Handle arrow operator */
    if (expr->data.member_expr.is_arrow) {
        if (!mcc_type_is_pointer(obj_type)) {
            mcc_error_at(sema->ctx, expr->location,
                         "member reference type is not a pointer");
            return NULL;
        }
        obj_type = obj_type->data.pointer.pointee;
    }
    
    if (!mcc_type_is_record(obj_type)) {
        mcc_error_at(sema->ctx, expr->location, SEMA_ERR_NOT_STRUCT_OR_UNION);
        return NULL;
    }
    
    size_t matches = count_promoted_members(
        obj_type, expr->data.member_expr.member);
    if (matches > 1) {
        mcc_error_at(sema->ctx, expr->location,
                     "member '%s' is ambiguous through anonymous records",
                     expr->data.member_expr.member);
        return NULL;
    }

    mcc_struct_field_t *field = mcc_type_find_field(
        obj_type, expr->data.member_expr.member);
    if (!field) {
        mcc_error_at(sema->ctx, expr->location,
                     SEMA_ERR_NO_MEMBER, expr->data.member_expr.member);
        return NULL;
    }
    
    expr->type = field->type;
    if (obj_type->qualifiers & (QUAL_CONST | QUAL_VOLATILE))
        expr->type = mcc_type_qualified(sema->types, field->type, field->type->qualifiers | (obj_type->qualifiers & (QUAL_CONST | QUAL_VOLATILE)));

    return expr->type;
}

/* ============================================================
 * Cast Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_cast_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    sema_analyze_expr(sema, expr->data.cast_expr.expr);
    expr->type = expr->data.cast_expr.target_type;
    return expr->type;
}

/* ============================================================
 * Sizeof Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_sizeof_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *operand_type = expr->data.sizeof_expr.type_arg;
    mcc_ast_node_t *operand = expr->data.sizeof_expr.expr_arg;
    if (expr->data.sizeof_expr.type_arg) {
        /* sizeof(type) */
    } else if (operand && operand->kind == AST_STRING_LIT) {
        /* A string literal is an array of its characters and the
         * terminator; it only decays to a pointer elsewhere. */
        operand_type = mcc_type_array(sema->types, mcc_type_char(sema->types), operand->data.string_lit.length + 1);
        sema_analyze_expr(sema, operand);
        expr->data.sizeof_expr.type_arg = operand_type;
        expr->data.sizeof_expr.expr_arg = NULL;
    } else if (operand) {
        operand_type = sema_analyze_expr(sema,
                                         expr->data.sizeof_expr.expr_arg);
    }
    if (sema_is_bitfield(operand)) {
        mcc_error_at(sema->ctx, expr->location, "sizeof applied to a bit-field");
        return NULL;
    }
    operand_type = mcc_type_through_typedefs(operand_type);
    if (!operand_type || mcc_type_is_function(operand_type) ||
        !sema_check_complete_type(sema, operand_type, expr->location)) {
        mcc_error_at(sema->ctx, expr->location,
                     "sizeof requires a complete object type");
        return NULL;
    }
    /* An array of a VLA is one too (C11 6.7.6.2p4: int a[2][n]). */
    if (mcc_type_has_vla(operand_type)) {
        /* Correct C semantics retain the evaluated VLA bound from its
         * declaration. MCC currently retains only the source expression;
         * reevaluating it here would duplicate side effects. Fail closed. */
        mcc_error_at(sema->ctx, expr->location,
                     "sizeof on a variable-length array is not implemented");
        return NULL;
    }
    expr->type = mcc_type_size_t(sema->types);
    return expr->type;
}

/* ============================================================
 * Comma Expression Analysis
 * ============================================================ */

mcc_type_t *sema_analyze_comma_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    sema_analyze_expr(sema, expr->data.comma_expr.left);
    mcc_type_t *right_type = sema_analyze_expr(sema, expr->data.comma_expr.right);
    expr->type = right_type;
    return expr->type;
}

/* ============================================================
 * Init List Analysis
 * ============================================================ */

static mcc_type_t *analyze_init_list(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    for (size_t i = 0; i < expr->data.init_list.num_exprs; i++) {
        mcc_ast_node_t *elem = expr->data.init_list.exprs[i];
        sema_analyze_expr(sema, elem);
        
        /* Try to fold constant expressions to integer literals */
        if (elem && elem->kind != AST_INT_LIT && elem->kind != AST_CHAR_LIT) {
            int64_t val;
            if (sema_eval_const_expr(sema, elem, &val)) {
                /* Replace with integer literal */
                elem->kind = AST_INT_LIT;
                elem->data.int_lit.value = (uint64_t)val;
                elem->data.int_lit.suffix = INT_SUFFIX_NONE;
            }
        }
    }
    return NULL; /* Init list type depends on context */
}

/* ============================================================
 * Main Expression Analysis Entry Point
 * ============================================================ */

/* The type a generic selection's controlling expression of type `type`
 * selects by: the type after lvalue conversion, unqualified, an array or a
 * function decayed to a pointer (C11 6.5.1.1p2, DR 481); a bit-field
 * member's declared type. */
static mcc_type_t *sema_generic_controlling_type(mcc_sema_t *sema, mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type)
        return NULL;
    if (type->kind == TYPE_ARRAY || type->kind == TYPE_FUNCTION)
        return mcc_type_decay(sema->types, type);
    return mcc_type_qualified(sema->types, mcc_type_unbitfield(sema->types, type), QUAL_NONE);
}

/* _Generic(expr, T1: e1, ..., default: ed): the association whose type is
 * compatible with the controlling expression's (sema_generic_controlling_type),
 * else the default one, gives the selection its type and value.  Every
 * association is analysed, the ones not selected too; no two may have
 * compatible types, and without a default one must match (C11 6.5.1.1p2). */
static mcc_type_t *sema_analyze_generic(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    mcc_type_t *ctrl = sema_analyze_expr(sema, expr->data.generic_expr.controlling_expr);
    mcc_type_t *controlling = ctrl ? sema_generic_controlling_type(sema, ctrl) : NULL;
    mcc_ast_node_t *selected = NULL;
    mcc_type_t *result = NULL;
    for (mcc_generic_assoc_t *a = expr->data.generic_expr.associations; a; a = a->next) {
        mcc_type_t *type = a->expr ? sema_analyze_expr(sema, a->expr) : NULL;
        for (mcc_generic_assoc_t *earlier = expr->data.generic_expr.associations; earlier != a; earlier = earlier->next) {
            if (a->type && earlier->type && mcc_type_is_compatible_qualified(a->type, earlier->type)) {
                mcc_error_at(sema->ctx, a->expr ? a->expr->location : expr->location,
                             "type '%s' in generic association compatible with previously specified type '%s'", mcc_type_to_string(a->type),
                             mcc_type_to_string(earlier->type));
                break;
            }
        }
        if (!selected && a->type && controlling && mcc_type_is_compatible_qualified(a->type, controlling)) {
            selected = a->expr;
            result = type;
        }
    }
    mcc_ast_node_t *fallback = expr->data.generic_expr.default_expr;
    mcc_type_t *fallback_type = fallback ? sema_analyze_expr(sema, fallback) : NULL;
    if (!selected && fallback) {
        selected = fallback;
        result = fallback_type;
    }
    if (!selected && controlling) {
        mcc_error_at(sema->ctx, expr->location, "controlling expression type '%s' not compatible with any generic association type",
                     mcc_type_to_string(controlling));
    }
    expr->data.generic_expr.selected_expr = selected;
    expr->type = result;
    return result;
}

mcc_type_t *sema_analyze_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    if (!expr) return NULL;
    
    switch (expr->kind) {
        case AST_INT_LIT:
            return analyze_int_lit(sema, expr);
            
        case AST_FLOAT_LIT:
            return analyze_float_lit(sema, expr);
            
        case AST_CHAR_LIT:
            return analyze_char_lit(sema, expr);
            
        case AST_STRING_LIT:
            return analyze_string_lit(sema, expr);
            
        case AST_IDENT_EXPR:
            return analyze_ident_expr(sema, expr);
            
        case AST_BINARY_EXPR:
            return sema_analyze_binary_expr(sema, expr);
            
        case AST_UNARY_EXPR:
            return sema_analyze_unary_expr(sema, expr);
            
        case AST_TERNARY_EXPR:
            return sema_analyze_ternary_expr(sema, expr);
            
        case AST_CALL_EXPR:
            return sema_analyze_call_expr(sema, expr);
            
        case AST_SUBSCRIPT_EXPR:
            return sema_analyze_subscript_expr(sema, expr);
            
        case AST_MEMBER_EXPR:
            return sema_analyze_member_expr(sema, expr);
            
        case AST_CAST_EXPR:
            return sema_analyze_cast_expr(sema, expr);
            
        case AST_SIZEOF_EXPR:
            return sema_analyze_sizeof_expr(sema, expr);

        case AST_COMMA_EXPR:
            return sema_analyze_comma_expr(sema, expr);

        case AST_INIT_LIST:
            return analyze_init_list(sema, expr);

        case AST_DESIGNATED_INIT:
            /* Only reachable outside an object initializer; brace
             * initializers resolve designators in sema_init.c. */
            mcc_error_at(sema->ctx, expr->location,
                         "designated initializer outside an initializer list");
            return NULL;

        case AST_COMPOUND_LIT: {
            /* C99 6.5.2.5: an unnamed object of the given type, initialized
             * like a declaration.  It is an lvalue. */
            mcc_type_t *type = sema_resolve_type(sema, expr->data.compound_lit.type);
            mcc_ast_node_t *init = expr->data.compound_lit.init;
            if (!type || !init || init->kind != AST_INIT_LIST) {
                mcc_error_at(sema->ctx, expr->location,
                             "invalid compound literal");
                return NULL;
            }
            mcc_type_t *object = mcc_type_through_typedefs(type);
            if (mcc_type_has_vla(object)) {
                mcc_error_at(sema->ctx, expr->location,
                             "compound literal has variable-length array type");
                return NULL;
            }
            type = sema_resolve_initializer(sema, type, init);
            object = mcc_type_through_typedefs(type);
            sema_check_object_alignment(sema, object, 0, !mcc_symtab_is_global_scope(sema->symtab), "a compound literal", expr->location);
            if (mcc_type_is_unsized_array(object)) {
                mcc_error_at(sema->ctx, expr->location,
                             "compound literal has incomplete array type");
                return NULL;
            }
            expr->data.compound_lit.type = type;
            expr->type = type;
            return type;
        }

        case AST_ALIGNOF_EXPR:
            /* _Alignof(type) yields a size_t constant. If an expression
             * form was used (GNU extension), analyse it first to pin down
             * the type, then drop the expression. */
            {
                mcc_type_t *operand_type = expr->data.alignof_expr.type_arg;
                if (expr->data.alignof_expr.expr_arg)
                    operand_type = sema_analyze_expr(
                        sema, expr->data.alignof_expr.expr_arg);
                operand_type = mcc_type_through_typedefs(operand_type);
                if (!operand_type || mcc_type_is_function(operand_type) ||
                    !sema_check_complete_type(sema, operand_type,
                                              expr->location)) {
                    mcc_error_at(sema->ctx, expr->location,
                                 "_Alignof requires a complete object type");
                    return NULL;
                }
            }
            expr->type = mcc_type_size_t(sema->types);
            return expr->type;

        case AST_NULL_PTR:
            /* MCC has no distinct nullptr_t yet.  Represent the value as
             * void * for the existing conversion machinery; the AST kind,
             * rather than this surrogate type, retains its null-constant
             * semantics. */
            expr->type = mcc_type_pointer(sema->types,
                                          mcc_type_void(sema->types));
            return expr->type;

        case AST_STMT_EXPR: {
            /* GNU statement expression: ({ ... ; expr; }). Its type is the
             * type of the last expression statement in the compound.
             * Analyse the inner compound so labels/goto/variables are
             * processed normally, then pluck the last expr's type. */
            mcc_ast_node_t *stmt = expr->data.stmt_expr.stmt;
            if (stmt) sema_analyze_stmt(sema, stmt);

            mcc_type_t *last_type = mcc_type_void(sema->types);
            if (stmt && stmt->kind == AST_COMPOUND_STMT &&
                stmt->data.compound_stmt.num_stmts > 0) {
                mcc_ast_node_t *last = stmt->data.compound_stmt.stmts[
                    stmt->data.compound_stmt.num_stmts - 1];
                if (last && last->kind == AST_EXPR_STMT &&
                    last->data.expr_stmt.expr &&
                    last->data.expr_stmt.expr->type) {
                    last_type = last->data.expr_stmt.expr->type;
                }
            }
            expr->type = last_type;
            return last_type;
        }

        case AST_GENERIC_EXPR:
            return sema_analyze_generic(sema, expr);

        default:
            return NULL;
    }
}
