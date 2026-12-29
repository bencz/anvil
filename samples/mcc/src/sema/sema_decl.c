/*
 * MCC - Micro C Compiler
 * Semantic Analysis - Declaration Analysis
 * 
 * This file handles semantic analysis of declarations (functions, variables, etc.).
 */

#include "sema_internal.h"

/* A file-scope static declaration of `name`: it hides an earlier unit's
 * external one, and conflicts with a declaration of the unit before it
 * that gave the name external linkage, at block scope or, for a function,
 * at file scope (an object's is reported as conflicting linkage), C11
 * 6.2.2p4, p5 and p7. */
static bool sema_declare_static(mcc_sema_t *sema, const char *name, mcc_sym_kind_t kind, mcc_location_t loc)
{
    if (mcc_symtab_block_external(sema->symtab, name, kind)) {
        mcc_error_at(sema->ctx, loc, "static declaration of '%s' follows a block-scope declaration with external linkage", name);
        return false;
    }
    mcc_symbol_t *earlier = kind == SYM_FUNC ? mcc_symtab_lookup_current(sema->symtab, name) : NULL;
    if (earlier && earlier->kind == SYM_FUNC && earlier->unit == sema->symtab->unit && earlier->storage != STORAGE_STATIC) {
        mcc_error_at(sema->ctx, loc, "static declaration of '%s' follows a declaration with external linkage", name);
        return false;
    }
    mcc_symtab_hide_earlier_unit(sema->symtab, name);
    return true;
}

/* Reports a declaration of `name` with linkage, of `kind`, that names
 * through its linkage an earlier declaration of the other kind (an object
 * and a function); true when there is none (mcc_symtab_kind_conflict). */
static bool sema_check_linkage_kind(mcc_sema_t *sema, const char *name, mcc_sym_kind_t kind, bool external, mcc_location_t loc)
{
    const mcc_symbol_t *other = mcc_symtab_kind_conflict(sema->symtab, name, kind, external);
    if (!other)
        return true;
    mcc_error_at(sema->ctx, loc, "'%s' declared as %s, though it names %s through its linkage", name, kind == SYM_FUNC ? "a function" : "an object",
                 kind == SYM_FUNC ? "an object" : "a function");
    mcc_note(sema->ctx, "Previous declaration at %s:%d", other->location.filename, other->location.line);
    return false;
}

/* ============================================================
 * Function Declaration Analysis
 * ============================================================ */

bool sema_analyze_func_decl(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    decl->data.func_decl.func_type = sema_resolve_type(
        sema, decl->data.func_decl.func_type);
    /* Create function type */
    mcc_func_param_t *params = NULL;
    mcc_func_param_t *param_tail = NULL;
    
    /* Prototype scope: a parameter's bound reads the parameters before it,
     * which hide the enumerators of their names (the body defines them
     * again, reporting a repeated name there). */
    mcc_symtab_push_scope(sema->symtab);
    for (size_t i = 0; i < decl->data.func_decl.num_params; i++) {
        mcc_ast_node_t *p = decl->data.func_decl.params[i];
        p->data.param_decl.param_type = sema_resolve_type(
            sema, p->data.param_decl.param_type);
        const char *name = p->data.param_decl.name;
        if (name && !mcc_symtab_lookup_current(sema->symtab, name))
            mcc_symtab_define(sema->symtab, name, SYM_PARAM, p->data.param_decl.param_type, p->location);
        /* A parameter, like the result, is an object on the stack. */
        sema_check_object_alignment(sema, p->data.param_decl.param_type, 0, true, "a parameter", p->location);
        mcc_func_param_t *param = mcc_alloc(sema->ctx, sizeof(mcc_func_param_t));
        param->name = p->data.param_decl.name;
        param->type = p->data.param_decl.param_type;
        param->next = NULL;
        
        if (!params) params = param;
        if (param_tail) param_tail->next = param;
        param_tail = param;
    }
    mcc_symtab_pop_scope(sema->symtab);
    
    if (decl->data.func_decl.func_type && !mcc_type_is_void(decl->data.func_decl.func_type))
        sema_check_object_alignment(sema, decl->data.func_decl.func_type, 0, true, "the result", decl->location);
    mcc_type_t *func_type = mcc_type_function(sema->types,
        decl->data.func_decl.func_type,
        params,
        (int)decl->data.func_decl.num_params,
        decl->data.func_decl.is_variadic);
    if (func_type)
        func_type->data.function.is_oldstyle = decl->data.func_decl.is_oldstyle;
    decl->data.func_decl.declared_type = func_type;
    
    /* Check for implicit int return type (C89 only) */
    if (!decl->data.func_decl.func_type) {
        if (sema_has_implicit_int(sema)) {
            mcc_warning_at(sema->ctx, decl->location,
                           "implicit int return type is deprecated");
            decl->data.func_decl.func_type = mcc_type_int(sema->types);
        } else {
            mcc_error_at(sema->ctx, decl->location,
                         "missing return type (implicit int not allowed in C99+)");
        }
    }
    
    /* Define function symbol */
    bool file_function = mcc_symtab_is_global_scope(sema->symtab);
    if (decl->data.func_decl.is_static && file_function && !sema_declare_static(sema, decl->data.func_decl.name, SYM_FUNC, decl->location))
        return false;
    const mcc_symbol_t *linked = file_function ? mcc_symtab_lookup_current(sema->symtab, decl->data.func_decl.name)
                                               : mcc_symtab_linked_declaration(sema->symtab, decl->data.func_decl.name, SYM_FUNC);
    bool external = !decl->data.func_decl.is_static && !(linked && linked->kind == SYM_FUNC && mcc_symbol_links_internally(linked));
    if (!sema_check_linkage_kind(sema, decl->data.func_decl.name, SYM_FUNC, external, decl->location))
        return false;
    mcc_symbol_t *sym = mcc_symtab_define(sema->symtab,
        decl->data.func_decl.name,
        SYM_FUNC,
        func_type,
        decl->location);
    decl->data.func_decl.symbol = sym;
    if (sym && decl->data.func_decl.is_static)
        sym->storage = STORAGE_STATIC;
    if (sym && decl->data.func_decl.is_noreturn)
        sym->is_noreturn = true;
    if (sym && decl->data.func_decl.is_cold)
        sym->is_cold = true;
    if (sym && decl->data.func_decl.is_pure)
        sym->is_pure = true;
    if (sym && decl->data.func_decl.is_const_call)
        sym->is_const_call = true;
    
    if (sym && decl->data.func_decl.is_definition) {
        if (sym->is_defined) {
            mcc_error_at(sema->ctx, decl->location,
                         "redefinition of function '%s'", decl->data.func_decl.name);
            return false;
        }
        
        sym->is_defined = true;
        sym->ast_node = decl;
        
        /* Analyze function body */
        sema->current_func = sym;
        sema->current_return_type = decl->data.func_decl.func_type;
        
        mcc_symtab_push_function_scope(sema->symtab);
        
        /* Define parameters */
        for (size_t i = 0; i < decl->data.func_decl.num_params; i++) {
            mcc_ast_node_t *p = decl->data.func_decl.params[i];
            if (p->data.param_decl.name) {
                mcc_symtab_define(sema->symtab,
                    p->data.param_decl.name,
                    SYM_PARAM,
                    p->data.param_decl.param_type,
                    p->location);
            }
            /* Its bounds may read the parameters before it. */
            sema_analyze_vla_bounds(sema, p->data.param_decl.param_type);
        }
        
        sema_analyze_stmt(sema, decl->data.func_decl.body);

        /* Before popping the function scope, walk the label namespace and
         * flag any label that was referenced by goto but never defined. */
        mcc_scope_t *fn_scope = mcc_symtab_current_scope(sema->symtab);
        while (fn_scope && !fn_scope->is_function_scope) {
            fn_scope = fn_scope->parent;
        }
        if (fn_scope && fn_scope->labels) {
            for (size_t i = 0; i < fn_scope->label_table_size; i++) {
                mcc_symbol_t *lbl = fn_scope->labels[i];
                for (; lbl; lbl = lbl->next) {
                    if (!lbl->is_defined) {
                        mcc_error_at(sema->ctx, lbl->location,
                            "label '%s' used but not defined", lbl->name);
                    }
                }
            }
        }

        mcc_symtab_pop_scope(sema->symtab);
        
        sema->current_func = NULL;
        sema->current_return_type = NULL;
    }
    
    return true;
}

/* The constants of an enum `type` defines, in the scope of the declaration
 * that defines it, once: a declaration naming the enum again (another
 * typedef name, a later typedef of it) does not declare them again. */
static void declare_enum_constants(mcc_sema_t *sema, mcc_type_t *type, mcc_location_t location)
{
    type = mcc_type_canonical(type);
    if (!type || type->kind != TYPE_ENUM || !type->data.enumeration.is_complete || type->data.enumeration.constants_declared)
        return;
    type->data.enumeration.constants_declared = true;
    mcc_type_sync_variants(type);
    mcc_type_t *int_type = mcc_type_int(sema->types);
    for (mcc_enum_const_t *c = type->data.enumeration.constants; c; c = c->next) {
        mcc_symbol_t *sym = mcc_symtab_define(sema->symtab, c->name, SYM_ENUM_CONST, int_type, location);
        if (sym)
            sym->data.enum_value = (int)c->value;
    }
}

/* ============================================================
 * Variable Declaration Analysis
 * ============================================================ */

bool sema_analyze_var_decl(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    mcc_type_t *var_type = decl->data.var_decl.var_type;
    var_type = sema_resolve_type(sema, var_type);
    if (!var_type) {
        mcc_error_at(sema->ctx, decl->location,
                     "could not resolve declaration type");
        return false;
    }
    decl->data.var_decl.var_type = var_type;
    declare_enum_constants(sema, mcc_type_through_typedefs(var_type), decl->location);
    sema_analyze_vla_bounds(sema, var_type);
    if (decl->data.var_decl.init && mcc_type_has_vla(var_type))
        mcc_error_at(sema->ctx, decl->location, "a variable-length array may not be initialized");
    
    /* Check for complete type. Exemptions:
     *  - an extern declaration: it defines no object, and a declaration
     *    of an object may have an incomplete type (C11 6.2.5p22, 6.7p7);
     *  - an array with an initializer: the size is inferred from the init.
     *  - a file-scope tentative definition of an array with external
     *    linkage: a later declaration or the end of the translation unit
     *    completes it (C11 6.9.2p2; with internal linkage it must be
     *    complete, 6.9.2p3).
     *  - a VLA: the "length is 0" at compile time is expected; the size
     *    is determined at runtime by the length_expr.
     * An array's element type must be complete in every case (6.7.6.2p1). */
    if (!sema_check_complete_type(sema, var_type, decl->location)) {
        mcc_type_t *object = mcc_type_through_typedefs(var_type);
        bool exempt = decl->data.var_decl.is_extern && !decl->data.var_decl.init;
        if (mcc_type_is_array(object)) {
            if (decl->data.var_decl.init) exempt = true;
            if (object->data.array.is_vla) exempt = true;
            if (mcc_symtab_is_global_scope(sema->symtab) && !decl->data.var_decl.is_static) exempt = true;
            if (!sema_check_complete_type(sema, object->data.array.element, decl->location)) exempt = false;
        }
        if (!exempt) {
            mcc_error_at(sema->ctx, decl->location,
                         "variable has incomplete type");
        }
    }
    
    /* Check for void type */
    if (mcc_type_is_void(var_type)) {
        mcc_error_at(sema->ctx, decl->location,
                     "variable has void type");
        return false;
    }

    /* _Alignas never weakens the object's own alignment (C11 6.7.5p4), and
     * the object's alignment (its _Alignas or its type's, which a member's
     * _Alignas raises) is at most what the target gives an object of its
     * storage duration. */
    bool file_scope = mcc_symtab_is_global_scope(sema->symtab);
    size_t natural = mcc_type_alignof(var_type);
    size_t align = decl->data.var_decl.alignment;
    if (align && align < natural)
        mcc_error_at(sema->ctx, decl->location, "_Alignas(%zu) is weaker than '%s''s alignment (%zu)", align, decl->data.var_decl.name, natural);
    if (!decl->data.var_decl.is_extern) {
        char what[160];
        snprintf(what, sizeof(what), "'%s'", decl->data.var_decl.name);
        sema_check_object_alignment(sema, var_type, align, !file_scope && !decl->data.var_decl.is_static, what, decl->location);
    }
    
    /* File-scope declarations and tentative definitions share one symbol.
     * Only a second initializer is a duplicate definition. Block locals keep
     * the ordinary same-scope redefinition checks. */
    if (file_scope && decl->data.var_decl.is_static && !sema_declare_static(sema, decl->data.var_decl.name, SYM_VAR, decl->location))
        return false;
    mcc_symbol_t *sym = file_scope ? mcc_symtab_lookup_current(sema->symtab, decl->data.var_decl.name) : NULL;
    if (sym && sym->kind == SYM_VAR)
    {
        sym->unit = sema->symtab->unit;
        if (!mcc_type_is_compatible(sym->type, var_type))
        {
            mcc_error_at(sema->ctx, decl->location, "conflicting types for variable '%s'", decl->data.var_decl.name);
            return false;
        }

        bool static_linkage = sym->storage == STORAGE_STATIC;
        if ((decl->data.var_decl.is_static && !static_linkage) ||
            (!decl->data.var_decl.is_static && !decl->data.var_decl.is_extern && static_linkage))
        {
            mcc_error_at(sema->ctx, decl->location, "conflicting linkage for variable '%s'", decl->data.var_decl.name);
            return false;
        }

        if (decl->data.var_decl.init && sym->is_defined)
        {
            mcc_error_at(sema->ctx, decl->location, "redefinition of variable '%s'", decl->data.var_decl.name);
            return false;
        }
    }
    else
    {
        /* A block-scope extern names the object its linked declaration
         * declares: a unit's static one, renamed when the unit closes. */
        bool block_extern = !file_scope && decl->data.var_decl.is_extern;
        mcc_symbol_t *linked = block_extern ? mcc_symtab_linked_declaration(sema->symtab, decl->data.var_decl.name, SYM_VAR)
                                            : NULL;
        /* Every declaration of one object agrees on its type (C11 6.2.7p2):
         * the one it links to, or a block-scope one before the file-scope
         * declaration. */
        mcc_symbol_t *earlier = linked ? linked
                                       : file_scope ? mcc_symtab_block_declaration(sema->symtab, decl->data.var_decl.name, SYM_VAR) : NULL;
        if (earlier && earlier->type && !mcc_type_is_compatible(earlier->type, var_type))
        {
            mcc_error_at(sema->ctx, decl->location, "conflicting types for variable '%s'", decl->data.var_decl.name);
            return false;
        }
        bool external = file_scope ? !decl->data.var_decl.is_static : !mcc_symbol_links_internally(linked);
        if ((file_scope || block_extern) && !sema_check_linkage_kind(sema, decl->data.var_decl.name, SYM_VAR, external, decl->location))
            return false;
        sym = mcc_symtab_define(sema->symtab, decl->data.var_decl.name, SYM_VAR, var_type, decl->location);
        if (sym && block_extern && !mcc_symtab_record_block_linkage(sema->symtab, sym))
            return false;
        if (sym)
        {
            sym->entity = mcc_symbol_entity(linked);
            if (decl->data.var_decl.is_static)
                sym->storage = STORAGE_STATIC;
            else if (decl->data.var_decl.is_extern)
                sym->storage = STORAGE_EXTERN;
            else
                sym->storage = STORAGE_NONE;
        }
    }

    decl->data.var_decl.symbol = sym;
    if (sym && decl->data.var_decl.init)
        sym->is_defined = true;
    
    if (sym && decl->data.var_decl.init &&
        decl->data.var_decl.init->kind == AST_INIT_LIST) {
        /* Brace initializers are resolved against the declared object; an
         * array of unknown size takes its length from the initializer. */
        mcc_type_t *complete = sema_resolve_initializer(
            sema, var_type, decl->data.var_decl.init);
        if (complete != var_type) {
            decl->data.var_decl.var_type = complete;
            if (sym->type == var_type) sym->type = complete;
        }
    } else if (sym && decl->data.var_decl.init) {
        mcc_type_t *init_type = sema_analyze_expr(sema, decl->data.var_decl.init);

        if (mcc_type_is_integer(var_type) || mcc_type_is_floating(var_type))
            sema_fold_integer_constants(sema, decl->data.var_decl.init);

        /* Complete an array of unknown bound from its initializer.  Keeping a
         * zero-length surrogate here made codegen emit a zero-sized global
         * for perfectly ordinary declarations such as `char s[] = "x"`. */
        if (mcc_type_is_unsized_array(var_type)) {
            mcc_ast_node_t *init = decl->data.var_decl.init;
            mcc_type_t *element = mcc_type_through_typedefs(var_type)->data.array.element;
            if (init->kind == AST_STRING_LIT && element->kind == TYPE_CHAR) {
                mcc_type_t *complete = mcc_type_array(sema->types, element, strlen(init->data.string_lit.value) + 1);
                if (complete) {
                    decl->data.var_decl.var_type = complete;
                    if (sym->type == var_type) sym->type = complete;
                    var_type = complete;
                }
            }
        }
        /* A string literal initializes an array of any character type
         * (C11 6.7.9p14), signed or unsigned char too. */
        mcc_type_t *object = mcc_type_through_typedefs(var_type);
        bool string_into_chars = decl->data.var_decl.init->kind == AST_STRING_LIT && object->kind == TYPE_ARRAY &&
                                 object->data.array.element->kind == TYPE_CHAR;
        if (init_type && !string_into_chars) {
            sema_check_assignment_compat(sema, var_type, init_type, decl->location);
        }
    }

    /* A later declaration completing an array of unknown size gives the
     * object the composite type, the one with the size (C11 6.2.7p3): what
     * follows sees the complete type. */
    mcc_type_t *declared = decl->data.var_decl.var_type;
    mcc_type_t *sized = mcc_type_through_typedefs(declared);
    if (sym && sym->type != declared && mcc_type_is_unsized_array(sym->type) && mcc_type_is_array(sized) && sized->data.array.length != 0)
        sym->type = declared;

    return true;
}

/* ============================================================
 * Typedef Declaration Analysis
 * ============================================================ */

static bool analyze_typedef_decl(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    mcc_type_t *type = decl->data.typedef_decl.type;
    type = sema_resolve_type(sema, type);
    decl->data.typedef_decl.type = type;
    sema_analyze_vla_bounds(sema, type);
    
    declare_enum_constants(sema, type, decl->location);
    
    mcc_symtab_define(sema->symtab,
        decl->data.typedef_decl.name,
        SYM_TYPEDEF,
        type,
        decl->location);
    return true;
}

/* ============================================================
 * Struct/Union Declaration Analysis
 * ============================================================ */

static bool analyze_static_assert(mcc_sema_t *sema, mcc_ast_node_t *decl);

static bool analyze_struct_decl(mcc_sema_t *sema, mcc_ast_node_t *decl, bool is_union)
{
    /* Register the tag in symbol table if named */
    if (decl->data.struct_decl.tag && decl->data.struct_decl.struct_type) {
        mcc_symtab_define_tag(sema->symtab,
            decl->data.struct_decl.tag,
            is_union ? SYM_UNION : SYM_STRUCT,
            decl->data.struct_decl.struct_type,
            decl->location);
    }

    bool success = true;
    mcc_type_t *record = decl->data.struct_decl.struct_type;
    if (record) {
        for (mcc_record_assert_t *item = record->data.record.static_asserts;
             item; item = item->next) {
            mcc_ast_node_t assertion = { 0 };
            assertion.kind = AST_STATIC_ASSERT;
            assertion.location = item->location;
            assertion.data.static_assert_decl.expr = item->expr;
            assertion.data.static_assert_decl.message = item->message;
            if (!analyze_static_assert(sema, &assertion)) success = false;
        }
    }
    return success;
}

/* ============================================================
 * Enum Declaration Analysis
 * ============================================================ */

static bool analyze_enum_decl(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    /* Get the enum type from the declaration */
    mcc_type_t *enum_type = decl->data.enum_decl.enum_type;
    if (!enum_type) return true;
    
    /* Register the enum tag in symbol table if named */
    if (decl->data.enum_decl.tag) {
        mcc_symtab_define_tag(sema->symtab,
            decl->data.enum_decl.tag,
            SYM_ENUM,
            enum_type,
            decl->location);
    }
    
    declare_enum_constants(sema, enum_type, decl->location);
    return true;
}

/* ============================================================
 * Static Assert Analysis (C11)
 * ============================================================ */

static bool analyze_static_assert(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    if (!sema_has_static_assert(sema)) {
        mcc_error_at(sema->ctx, decl->location,
                     "_Static_assert requires C11 or later");
        return false;
    }

    if (!sema_analyze_expr(sema, decl->data.static_assert_decl.expr))
    {
        return false;
    }

    int64_t result;
    if (!sema_eval_const_expr(sema, decl->data.static_assert_decl.expr, &result))
    {
        mcc_error_at(sema->ctx, decl->location,
                     "static assertion expression is not constant");
        return false;
    }

    if (!result) {
        if (decl->data.static_assert_decl.message)
        {
            mcc_error_at(sema->ctx, decl->location, "static assertion failed: %s", decl->data.static_assert_decl.message);
        }
        else
        {
            mcc_error_at(sema->ctx, decl->location,
                         "static assertion failed");
        }
        return false;
    }
    
    return true;
}

/* ============================================================
 * Main Declaration Analysis Entry Point
 * ============================================================ */

bool sema_analyze_decl(mcc_sema_t *sema, mcc_ast_node_t *decl)
{
    if (!decl) return true;
    
    switch (decl->kind) {
        case AST_FUNC_DECL:
            return sema_analyze_func_decl(sema, decl);
            
        case AST_VAR_DECL:
            return sema_analyze_var_decl(sema, decl);
            
        case AST_DECL_LIST: {
            /* Multiple declarations: int a, b, c; */
            bool success = true;
            for (size_t i = 0; i < decl->data.decl_list.num_decls; i++) {
                if (!sema_analyze_decl(sema, decl->data.decl_list.decls[i])) {
                    success = false;
                }
            }
            return success;
        }
            
        case AST_TYPEDEF_DECL:
            return analyze_typedef_decl(sema, decl);
            
        case AST_STRUCT_DECL:
            return analyze_struct_decl(sema, decl, false);
            
        case AST_UNION_DECL:
            return analyze_struct_decl(sema, decl, true);
            
        case AST_ENUM_DECL:
            return analyze_enum_decl(sema, decl);
            
        case AST_STATIC_ASSERT:
            return analyze_static_assert(sema, decl);
            
        default:
            return true;
    }
}
