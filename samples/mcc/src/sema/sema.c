/*
 * MCC - Micro C Compiler
 * Semantic Analysis Main Module
 * 
 * This file contains the public API and core operations for semantic
 * analysis. The actual analysis logic is split into:
 * - sema_expr.c  - Expression analysis
 * - sema_stmt.c  - Statement analysis
 * - sema_decl.c  - Declaration analysis
 * - sema_type.c  - Type checking utilities
 * - sema_const.c - Constant expression evaluation
 */

#include "sema_internal.h"

/* ============================================================
 * Sema Creation/Destruction
 * ============================================================ */

mcc_sema_t *mcc_sema_create(mcc_context_t *ctx)
{
    if (!ctx) return NULL;
    mcc_sema_t *sema = mcc_alloc(ctx, sizeof(mcc_sema_t));
    if (!sema) return NULL;
    sema->ctx = ctx;
    sema->types = mcc_type_context_create(ctx);
    if (!sema->types) return NULL;
    sema->symtab = mcc_symtab_create(ctx, sema->types);
    if (!sema->symtab) return NULL;
    sema->current_func = NULL;
    sema->current_return_type = NULL;
    sema->loop_depth = 0;
    sema->switch_depth = 0;
    sema->callee = NULL;
    return sema;
}

void mcc_sema_destroy(mcc_sema_t *sema)
{
    (void)sema; /* Arena allocated */
}

/* ============================================================
 * Main Analysis Entry Points
 * ============================================================ */

/* Calls `visit` on each file-scope object declaration, in order. */
static void each_file_object(mcc_sema_t *sema, mcc_ast_node_t *ast, void (*visit)(mcc_sema_t *, mcc_ast_node_t *))
{
    for (size_t i = 0; i < ast->data.translation_unit.num_decls; i++) {
        mcc_ast_node_t *decl = ast->data.translation_unit.decls[i];
        if (decl && decl->kind == AST_VAR_DECL)
            visit(sema, decl);
        else if (decl && decl->kind == AST_DECL_LIST)
            for (size_t j = 0; j < decl->data.decl_list.num_decls; j++)
                if (decl->data.decl_list.decls[j] && decl->data.decl_list.decls[j]->kind == AST_VAR_DECL)
                    visit(sema, decl->data.decl_list.decls[j]);
    }
}

/* Declarations that specify an alignment specify the same one, and the
 * object's definition (the initialized declaration, else the last tentative
 * one) specifies it if any does (C11 6.7.5p7). */
static void record_alignment(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    mcc_symbol_t *sym = decl->data.var_decl.symbol;
    size_t align = decl->data.var_decl.alignment;
    if (!sym)
        return;
    if (align && sym->alignment && align != sym->alignment)
        mcc_error_at(sema->ctx, decl->location, "redeclaration of '%s' has a different alignment (%zu, was %zu)", decl->data.var_decl.name, align,
                     sym->alignment);
    else if (align)
        sym->alignment = align;
    if (decl->data.var_decl.init) {
        sym->definition = decl;
        sym->definition_initialized = true;
    } else if (!decl->data.var_decl.is_extern && !sym->definition_initialized) {
        sym->definition = decl;
    }
}

/* An array of unknown size whose tentative definition no declaration
 * completes has one element at the end of the translation unit (C11
 * 6.9.2p2). */
static void complete_tentative_array(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    mcc_symbol_t *sym = decl->data.var_decl.symbol;
    if (!sym || sym->definition != decl || sym->definition_initialized || sym->storage == STORAGE_STATIC || !mcc_type_is_unsized_array(sym->type))
        return;
    mcc_type_t *type = mcc_type_through_typedefs(sym->type);
    mcc_type_t *complete = mcc_type_array(sema->types, type->data.array.element, 1);
    if (!complete)
        return;
    mcc_warning_at(sema->ctx, decl->location, "tentative array definition of '%s' assumed to have one element", decl->data.var_decl.name);
    sym->type = complete;
}

static void check_definition_alignment(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    mcc_symbol_t *sym = decl->data.var_decl.symbol;
    if (sym && sym->definition == decl && sym->alignment && decl->data.var_decl.alignment != sym->alignment)
        mcc_error_at(sema->ctx, decl->location, "_Alignas on a declaration of '%s' must be on its definition too", decl->data.var_decl.name);
}

bool mcc_sema_analyze(mcc_sema_t *sema, mcc_ast_node_t *ast)
{
    if (!ast || ast->kind != AST_TRANSLATION_UNIT) {
        return false;
    }
    
    for (size_t i = 0; i < ast->data.translation_unit.num_decls; i++) {
        sema_analyze_decl(sema, ast->data.translation_unit.decls[i]);
    }
    each_file_object(sema, ast, record_alignment);
    each_file_object(sema, ast, complete_tentative_array);
    each_file_object(sema, ast, check_definition_alignment);
    
    return !mcc_has_errors(sema->ctx);
}

bool mcc_sema_analyze_decl(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    return sema_analyze_decl(sema, decl);
}

bool mcc_sema_analyze_stmt(mcc_sema_t *sema, mcc_ast_node_t *stmt)
{
    return sema_analyze_stmt(sema, stmt);
}

mcc_type_t *mcc_sema_analyze_expr(mcc_sema_t *sema, mcc_ast_node_t *expr)
{
    return sema_analyze_expr(sema, expr);
}

/* ============================================================
 * Public Type Checking Utilities
 * ============================================================ */

bool mcc_sema_check_assignment(mcc_sema_t *sema, mcc_type_t *lhs, mcc_type_t *rhs,
                                mcc_location_t loc)
{
    return sema_check_assignment_compat(sema, lhs, rhs, loc);
}

bool mcc_sema_check_call(mcc_sema_t *sema, mcc_type_t *func_type,
                          mcc_ast_node_t **args, size_t num_args, mcc_location_t loc)
{
    if (!func_type) return false;

    /* Peel any pointer-to-function indirection. */
    mcc_type_t *ft = func_type;
    if (ft->kind == TYPE_POINTER && ft->data.pointer.pointee &&
        ft->data.pointer.pointee->kind == TYPE_FUNCTION) {
        ft = ft->data.pointer.pointee;
    }
    if (ft->kind != TYPE_FUNCTION) {
        mcc_error_at(sema->ctx, loc, "called object is not a function");
        return false;
    }

    size_t expected = ft->data.function.num_params;
    bool variadic = ft->data.function.is_variadic;

    /* An old-style declaration (no prototype: expected==0 and !variadic) is
     * treated as "any number of args"; the parser records this via num_params=0. */
    if (expected == 0 && !variadic) {
        return true;
    }

    if (num_args < expected || (!variadic && num_args > expected)) {
        mcc_error_at(sema->ctx, loc,
            "call has %zu argument(s); expected %s%zu",
            num_args, variadic ? "at least " : "", expected);
        return false;
    }

    /* Check each argument is assignment-compatible with its parameter. */
    mcc_func_param_t *param = ft->data.function.params;
    for (size_t i = 0; i < expected && param; i++, param = param->next) {
        mcc_ast_node_t *arg = args[i];
        if (!arg || !arg->type) continue;
        if (!sema_check_assignment_compat(sema, param->type, arg->type, loc)) {
            return false;
        }
    }
    return true;
}

bool mcc_sema_check_return(mcc_sema_t *sema, mcc_type_t *expr_type, mcc_location_t loc)
{
    mcc_type_t *want = sema->current_return_type;
    if (!want) return true; /* no enclosing function context */

    if (!expr_type) {
        /* bare `return;` */
        if (want->kind != TYPE_VOID) {
            mcc_error_at(sema->ctx, loc,
                "non-void function must return a value");
            return false;
        }
        return true;
    }

    if (want->kind == TYPE_VOID) {
        mcc_error_at(sema->ctx, loc, "void function should not return a value");
        return false;
    }

    if (!mcc_type_is_compatible(want, expr_type) &&
        !(mcc_type_is_arithmetic(want) && mcc_type_is_arithmetic(expr_type))) {
        mcc_warning_at(sema->ctx, loc,
            "incompatible return type: '%s' vs '%s'",
            mcc_type_to_string(expr_type), mcc_type_to_string(want));
    }
    return true;
}

/* ============================================================
 * Implicit Cast Insertion
 * ============================================================ */

mcc_ast_node_t *mcc_sema_implicit_cast(mcc_sema_t *sema, mcc_ast_node_t *expr,
                                        mcc_type_t *target)
{
    if (!expr || !target) return expr;
    if (mcc_type_is_same(expr->type, target)) return expr;
    
    mcc_ast_node_t *cast = mcc_ast_create(sema->ctx, AST_CAST_EXPR, expr->location);
    cast->data.cast_expr.target_type = target;
    cast->data.cast_expr.expr = expr;
    cast->type = target;
    return cast;
}

/* ============================================================
 * Constant Expression Evaluation (Public API)
 * ============================================================ */

bool mcc_sema_eval_const_expr(mcc_sema_t *sema, mcc_ast_node_t *expr, int64_t *result)
{
    return sema_eval_const_expr(sema, expr, result);
}
