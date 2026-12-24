/*
 * MCC - Micro C Compiler
 * Semantic Analysis - Type Checking Utilities
 * 
 * This file provides type checking and type conversion utilities.
 */

#include "sema_internal.h"

/* True when every identifier in `expr` is a visible enumerator, so the
 * expression can be analyzed and folded wherever it appears (a parameter
 * bound such as [n] names a parameter that is not in scope yet). */
static bool expr_names_only_enumerators(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    if (!expr) return true;
    switch (expr->kind) {
        case AST_INT_LIT:
        case AST_CHAR_LIT:
            return true;
        case AST_IDENT_EXPR: {
            mcc_symbol_t *sym = mcc_symtab_lookup(sema->symtab,
                                                  expr->data.ident_expr.name);
            return sym && sym->kind == SYM_ENUM_CONST;
        }
        case AST_UNARY_EXPR:
            return expr_names_only_enumerators(sema, expr->data.unary_expr.operand);
        case AST_BINARY_EXPR:
            return expr_names_only_enumerators(sema, expr->data.binary_expr.lhs) &&
                   expr_names_only_enumerators(sema, expr->data.binary_expr.rhs);
        case AST_TERNARY_EXPR:
            return expr_names_only_enumerators(sema, expr->data.ternary_expr.cond) &&
                   expr_names_only_enumerators(sema, expr->data.ternary_expr.then_expr) &&
                   expr_names_only_enumerators(sema, expr->data.ternary_expr.else_expr);
        case AST_CAST_EXPR:
            return expr_names_only_enumerators(sema, expr->data.cast_expr.expr);
        case AST_SIZEOF_EXPR:
        case AST_ALIGNOF_EXPR:
            /* The operand is not evaluated: its size is a constant unless
             * its type is variably modified (C11 6.6p6), which the
             * evaluation that follows refuses. */
            return true;
        default:
            return false;
    }
}

mcc_type_t *sema_resolve_type(mcc_sema_t *sema, mcc_type_t *type)
{
    if (!type) return NULL;
    if (type->kind == TYPE_TYPEOF_EXPR) {
        mcc_type_t *resolved = sema_analyze_expr(
            sema, type->data.typeof_expr.expr);
        if (!resolved) return NULL;
        /* Of a bit-field itself an error, as in GCC and Clang; of an
         * assignment to one, the declared type. */
        if (sema_is_bitfield(type->data.typeof_expr.expr)) {
            mcc_error_at(sema->ctx, type->data.typeof_expr.expr->location, "typeof applied to a bit-field");
            return NULL;
        }
        /* typeof_unqual drops the expression's qualifiers; qualifiers
         * written around typeof add to them.  Either way a qualified copy
         * (mcc_type_qualified): the expression's type is shared. */
        mcc_type_qual_t quals = type->data.typeof_expr.unqualified ? QUAL_NONE : resolved->qualifiers;
        return mcc_type_qualified(sema->types, mcc_type_unbitfield(sema->types, resolved), quals | type->qualifiers);
    }
    if (type->kind == TYPE_TYPEDEF) {
        mcc_type_t *underlying = sema_resolve_type(
            sema, type->data.typedef_ref.underlying);
        type->data.typedef_ref.underlying = underlying;
        if (underlying) {
            type->size = underlying->size;
            type->align = underlying->align;
        }
    } else if (type->kind == TYPE_POINTER) {
        type->data.pointer.pointee = sema_resolve_type(
            sema, type->data.pointer.pointee);
    } else if (type->kind == TYPE_ARRAY) {
        type->data.array.element = sema_resolve_type(
            sema, type->data.array.element);
        /* The parser only recognizes a literal bound; any other integer
         * constant expression (sizeof(T), 2 * N, an enumerator) makes an
         * ordinary array, not a VLA (C11 6.7.6.2p4). */
        int64_t length;
        mcc_type_t *element = type->data.array.element;
        mcc_ast_node_t *bound = type->data.array.length_expr;
        if (type->data.array.is_vla && bound && element &&
            expr_names_only_enumerators(sema, bound) &&
            sema_analyze_expr(sema, bound) &&
            sema_eval_const_expr(sema, bound, &length)) {
            if (length < 0) {
                mcc_error_at(sema->ctx, type->data.array.length_expr->location,
                             "array size is negative");
                length = 0;
            }
            type->data.array.is_vla = false;
            type->data.array.length_expr = NULL;
            type->data.array.length = (size_t)length;
            type->size = element->size * (size_t)length;
            type->align = element->align;
        }
    } else if (type->kind == TYPE_FUNCTION) {
        type->data.function.return_type = sema_resolve_type(
            sema, type->data.function.return_type);
        for (mcc_func_param_t *p = type->data.function.params; p; p = p->next) {
            p->type = sema_resolve_type(sema, p->type);
        }
    }
    return type;
}

void sema_analyze_vla_bounds(mcc_sema_t *sema, mcc_type_t *type)
{
    while (type) {
        if (type->kind == TYPE_TYPEDEF) {
            type = type->data.typedef_ref.underlying;
        } else if (type->kind == TYPE_POINTER) {
            type = type->data.pointer.pointee;
        } else if (type->kind == TYPE_ARRAY) {
            mcc_ast_node_t *bound = type->data.array.length_expr;
            if (type->data.array.is_vla && bound && !bound->type) {
                /* An expression in error has reported it already. */
                mcc_type_t *bound_type = sema_analyze_expr(sema, bound);
                if (bound_type && !mcc_type_is_integer(bound_type))
                    mcc_error_at(sema->ctx, bound->location, "variable-length array size is not an integer");
            }
            type = type->data.array.element;
        } else {
            break;
        }
    }
}

/* ============================================================
 * Type Checking Predicates
 * ============================================================ */

bool sema_check_lvalue(mcc_sema_t *sema, mcc_ast_node_t *expr, mcc_location_t loc)
{
    if (!expr) return false;
    
    switch (expr->kind) {
        case AST_IDENT_EXPR:
            /* Variable is an lvalue */
            return true;
            
        case AST_SUBSCRIPT_EXPR:
            /* Array subscript is an lvalue */
            return true;
            
        case AST_MEMBER_EXPR:
            /* Member access is an lvalue */
            return true;

        case AST_COMPOUND_LIT:
            /* C99 6.5.2.5p4: a compound literal is an lvalue */
            return true;

        case AST_GENERIC_EXPR:
            /* C11 6.5.1.1p4: its selected association's kind. */
            if (expr->data.generic_expr.selected_expr)
                return sema_check_lvalue(sema, expr->data.generic_expr.selected_expr, loc);
            break;
            
        case AST_UNARY_EXPR:
            /* Dereference is an lvalue */
            if (expr->data.unary_expr.op == UNOP_DEREF) {
                return true;
            }
            break;
            
        default:
            break;
    }
    
    mcc_error_at(sema->ctx, loc, SEMA_ERR_NOT_LVALUE);
    return false;
}

bool sema_check_scalar(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t loc, const char *context)
{
    if (!type) return false;
    
    if (!mcc_type_is_scalar(type)) {
        mcc_error_at(sema->ctx, loc, SEMA_ERR_NOT_SCALAR, context);
        return false;
    }
    return true;
}

bool sema_check_integer(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t loc, const char *context)
{
    if (!type) return false;
    
    if (!mcc_type_is_integer(type)) {
        mcc_error_at(sema->ctx, loc, SEMA_ERR_NOT_INTEGER, context);
        return false;
    }
    return true;
}

bool sema_check_pointer(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t loc, const char *context)
{
    (void)context;
    if (!type) return false;
    
    if (!mcc_type_is_pointer(type)) {
        mcc_error_at(sema->ctx, loc, SEMA_ERR_NOT_POINTER);
        return false;
    }
    return true;
}

bool sema_check_function(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t loc)
{
    if (!type) return false;
    
    if (!mcc_type_is_function(type)) {
        mcc_error_at(sema->ctx, loc, SEMA_ERR_NOT_FUNCTION);
        return false;
    }
    return true;
}

bool sema_check_complete_type(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t loc)
{
    (void)loc;
    if (!type) return false;
    type = mcc_type_through_typedefs(type);
    
    /* Void is incomplete */
    if (mcc_type_is_void(type)) {
        return false;
    }
    
    /* An array of unknown size is incomplete (GNU's zero-length T[0] is
     * not); a VLA is complete in C99, its element complete too. */
    if (mcc_type_is_array(type) && type->data.array.is_vla && !sema_has_vla(sema))
        return false;
    if (mcc_type_is_unsized_array(type))
        return false;
    /* So is an array of an incomplete element (C11 6.7.6.2p1). */
    if (mcc_type_is_array(type))
        return sema_check_complete_type(sema, type->data.array.element, loc);
    
    /* Forward-declared struct/union is incomplete */
    if (mcc_type_is_record(type) && !type->data.record.is_complete) {
        return false;
    }
    
    return true;
}

/* ============================================================
 * Assignment Compatibility
 * ============================================================ */

bool sema_check_object_alignment(mcc_sema_t *sema, mcc_type_t *type, size_t align, bool on_stack, const char *what, mcc_location_t loc)
{
    size_t required = mcc_object_alignment(type, align);
    size_t limit = on_stack ? sema->types->max_stack_align : sema->types->max_static_align;
    if (required <= limit)
        return true;
    mcc_error_at(sema->ctx, loc, "%s needs an alignment of %zu, more than the target gives %s objects (%zu)", what, required,
                 on_stack ? "automatic" : "static", limit);
    return false;
}

bool sema_check_assignment_compat(mcc_sema_t *sema, mcc_type_t *lhs, mcc_type_t *rhs, mcc_location_t loc)
{
    if (!lhs || !rhs) return false;

    /* An array operand is converted to a pointer to its first element
     * (C11 6.3.2.1p3) before it is assigned. */
    if (rhs->kind == TYPE_ARRAY) {
        mcc_type_t *decayed = mcc_type_decay(sema->types, rhs);
        if (decayed) rhs = decayed;
    }

    /* Same type */
    if (mcc_type_is_same(lhs, rhs)) return true;

    /* A structure or union of a compatible type, qualified or not
     * (C11 6.5.16.1p1). */
    if (mcc_type_is_record(lhs) && mcc_type_is_record(rhs) && mcc_type_is_compatible(lhs, rhs)) return true;

    /* Arithmetic types are compatible (implicit conversion) */
    if (mcc_type_is_arithmetic(lhs) && mcc_type_is_arithmetic(rhs)) return true;

    /* Pointer to void is compatible with any data pointer */
    if (mcc_type_is_pointer(lhs) && mcc_type_is_pointer(rhs)) {
        mcc_type_t *lhs_pointee = lhs->data.pointer.pointee;
        mcc_type_t *rhs_pointee = rhs->data.pointer.pointee;

        if (mcc_type_is_void(lhs_pointee) || mcc_type_is_void(rhs_pointee)) {
            return true;
        }

        /* Check pointer compatibility (ignoring qualifiers for now) */
        if (mcc_type_is_compatible(lhs_pointee, rhs_pointee)) {
            return true;
        }

        /* Genuine mismatch (e.g. int* vs struct*). Warn but accept so we
         * match gcc/clang default behaviour; callers that want a hard
         * error should pass -Werror. */
        mcc_warning_at(sema->ctx, loc,
                       "incompatible pointer types in assignment: '%s' vs '%s'",
                       mcc_type_to_string(lhs), mcc_type_to_string(rhs));
        return true;
    }

    /* Null pointer constant (integer 0) can be assigned to pointer */
    if (mcc_type_is_pointer(lhs) && mcc_type_is_integer(rhs)) {
        /* Without access to the expression we can't verify it's the
         * literal 0; assume it is and return true quietly to match
         * common code that assigns 0 to pointers. */
        return true;
    }

    /* Pointer can be assigned to integer (with warning) */
    if (mcc_type_is_integer(lhs) && mcc_type_is_pointer(rhs)) {
        mcc_warning_at(sema->ctx, loc,
                       "incompatible pointer to integer conversion");
        return true;
    }

    /* Function can be assigned to pointer-to-function (function decays to pointer) */
    if (mcc_type_is_pointer(lhs) && rhs->kind == TYPE_FUNCTION) {
        mcc_type_t *lhs_pointee = lhs->data.pointer.pointee;
        if (lhs_pointee && lhs_pointee->kind == TYPE_FUNCTION) {
            if (mcc_type_is_compatible(lhs_pointee, rhs)) {
                return true;
            }
            mcc_warning_at(sema->ctx, loc,
                           "incompatible function pointer types in assignment");
            return true;
        }
    }

    /* Array initialization from compatible array (e.g. char[] = "str") or
     * from pointer-to-compatible (rare); accept silently. Arrays vs
     * pointers with same element decay-equivalent also fine. */
    if (lhs->kind == TYPE_ARRAY && rhs->kind == TYPE_ARRAY) {
        if (mcc_type_is_compatible(lhs->data.array.element,
                                   rhs->data.array.element)) {
            return true;
        }
    }
    if (lhs->kind == TYPE_ARRAY && mcc_type_is_pointer(rhs)) {
        if (mcc_type_is_compatible(lhs->data.array.element,
                                   rhs->data.pointer.pointee)) {
            return true;
        }
    }

    /* Struct-to-struct assignment of the same (tagged) type was handled by
     * mcc_type_is_same at the top. Genuinely incompatible struct mismatches
     * are the main case we want to catch here. */
    if ((lhs->kind == TYPE_STRUCT || lhs->kind == TYPE_UNION) &&
        (rhs->kind == TYPE_STRUCT || rhs->kind == TYPE_UNION)) {
        mcc_error_at(sema->ctx, loc,
                     "incompatible record types in assignment: '%s' vs '%s'",
                     mcc_type_to_string(lhs), mcc_type_to_string(rhs));
        return false;
    }

    /* Everything else: warn but accept, matching historical behaviour. */
    mcc_warning_at(sema->ctx, loc,
                   "incompatible types in assignment: '%s' = '%s'",
                   mcc_type_to_string(lhs), mcc_type_to_string(rhs));
    return true;
}

/* ============================================================
 * Type Promotions and Conversions
 * ============================================================ */

bool sema_is_bitfield(mcc_ast_node_t *expr)
{
    expr = mcc_ast_designated(expr);
    return expr && expr->kind == AST_MEMBER_EXPR && expr->type && expr->type->bitfield_width;
}

mcc_type_t *sema_apply_integer_promotions(mcc_sema_t *sema, mcc_type_t *type)
{
    if (!type) return NULL;
    
    /* Integer promotion: types smaller than int are promoted to int */
    return mcc_type_promote(sema->types, type);
}

mcc_type_t *sema_apply_usual_conversions(mcc_sema_t *sema, mcc_type_t *lhs, mcc_type_t *rhs)
{
    if (!lhs || !rhs) return NULL;
    
    /* Usual arithmetic conversions */
    return mcc_type_common(sema->types, lhs, rhs);
}

mcc_type_t *sema_apply_array_decay(mcc_sema_t *sema, mcc_type_t *type)
{
    /* Previously duplicated mcc_type_decay's array logic here. Delegate
     * to the canonical implementation so both sides stay in sync. */
    return type && mcc_type_is_array(type) ? mcc_type_decay(sema->types, type) : type;
}

mcc_type_t *sema_apply_function_decay(mcc_sema_t *sema, mcc_type_t *type)
{
    return type && mcc_type_is_function(type) ? mcc_type_decay(sema->types, type) : type;
}

/* ============================================================
 * Null Pointer Constant Check
 * ============================================================ */

bool sema_is_null_pointer_constant(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    if (!expr) return false;
    
    /* Integer constant 0 */
    if (expr->kind == AST_INT_LIT && expr->data.int_lit.value == 0) {
        return true;
    }
    
    /* Cast of 0 to void* */
    if (expr->kind == AST_CAST_EXPR) {
        mcc_type_t *target = expr->data.cast_expr.target_type;
        if (mcc_type_is_pointer(target) && 
            mcc_type_is_void(target->data.pointer.pointee)) {
            return sema_is_null_pointer_constant(sema, expr->data.cast_expr.expr);
        }
    }
    
    /* C23: nullptr */
    if (sema_has_nullptr(sema) && expr->kind == AST_NULL_PTR) {
        return true;
    }
    
    return false;
}
