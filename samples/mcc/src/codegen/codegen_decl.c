/*
 * MCC - Micro C Compiler
 * Code Generator - Declaration Generation
 * 
 * This file handles code generation for declarations (functions, global variables).
 */

#include "codegen_internal.h"
#include <limits.h>

/* Generate code for function */
void codegen_func(mcc_codegen_t *cg, mcc_ast_node_t *func)
{
    if (!func->data.func_decl.is_definition) {
        /* Just a declaration, no code to generate */
        return;
    }
    
    /* The function type is the declared type's lowering, the one every
     * declaration of the function takes (codegen_declaration_type). */
    anvil_abi_value_plan_t result_plan;
    if (!codegen_abi_plan(cg, func->data.func_decl.func_type, true, &result_plan))
        return;
    size_t hidden = result_plan.kind == ANVIL_ABI_VALUE_INDIRECT ? 1 : 0;
    bool attrs_mode = codegen_abi_uses_param_attrs(cg);
    anvil_type_t *ret_type = result_plan.transport_type;
    mcc_type_t *declared_type = func->data.func_decl.declared_type;
    anvil_type_t *func_type = declared_type ? codegen_type(cg, declared_type) : NULL;
    if (!ret_type || !func_type)
        return;
    if (func->data.func_decl.num_params > (size_t)INT_MAX) {
        mcc_error(cg->mcc_ctx, "function parameter table overflow");
        return;
    }
    int num_params = (int)func->data.func_decl.num_params;
    
    /* Create function */
    mcc_symbol_t *func_sym = func->data.func_decl.symbol;
    if (!func_sym)
        func_sym = mcc_symtab_lookup(cg->symtab, func->data.func_decl.name);
    /* The linkage the first declaration gave (C11 6.2.2p4 and p5): `static int
     * f(void); int f(void) {...}` defines an internal function. */
    anvil_linkage_t linkage = func_sym ? codegen_symbol_linkage(func_sym)
                                       : func->data.func_decl.is_static ? ANVIL_LINK_INTERNAL : ANVIL_LINK_EXTERNAL;
    cg->current_func = anvil_func_create(cg->anvil_mod,
                                         codegen_link_name(func_sym, func->data.func_decl.name),
                                         func_type, linkage);
    if (!cg->current_func) {
        mcc_error_at(cg->mcc_ctx, func->location,
                     "cannot define function '%s': %s",
                     func->data.func_decl.name,
                     anvil_ctx_get_error(cg->anvil_ctx));
        return;
    }
    codegen_debug_loc(cg, func->location);
    anvil_debug_loc_t declared = anvil_get_debug_loc(cg->anvil_ctx);
    anvil_func_set_debug_loc(cg->current_func, declared.file, declared.line, declared.column);
    if (func->data.func_decl.declared_type)
        codegen_debug_function(cg, cg->current_func, func->data.func_decl.declared_type);
    codegen_mark_function(cg, cg->current_func, func_sym);
    anvil_func_set_fp_vectorization(cg->current_func, cg->mcc_ctx->options.fp_vectorization);
    anvil_func_set_fp_reassociation(cg->current_func, cg->mcc_ctx->options.fp_reassociation);
    anvil_func_set_fp_contraction(cg->current_func, cg->mcc_ctx->options.fp_contraction);
    /* -fno-builtin and -ffreestanding: loops do not become the memory routines. */
    anvil_func_set_loop_idioms(cg->current_func, !cg->mcc_ctx->options.no_builtin);
    anvil_func_set_fp_environment_access(cg->current_func, func->data.func_decl.fenv_access);
    cg->current_func_name = func->data.func_decl.name;  /* For __func__ (C99) */
    cg->current_return_type = func->data.func_decl.func_type;
    cg->current_result_pointer = hidden ? anvil_func_get_param(cg->current_func, 0) : NULL;
    
    /* anvil_func_create gave the body to the declaration every definition
     * takes up front (mcc_codegen_declare_definitions), so its symbol maps to
     * this function already. */
    anvil_func_t *registered = func_sym ? codegen_get_or_declare_func(cg, func_sym, NULL, NULL) : cg->current_func;
    if (registered != cg->current_func) {
        mcc_error_at(cg->mcc_ctx, func->location, "cannot define function '%s': %s", func->data.func_decl.name,
                     registered ? "its symbol names another function" : anvil_ctx_get_error(cg->anvil_ctx));
        return;
    }
    
    /* Builder failures inside the body are reported once, below. */
    anvil_ctx_clear_error(cg->anvil_ctx);

    /* Create entry block */
    anvil_block_t *entry = anvil_func_get_entry(cg->current_func);
    codegen_set_current_block(cg, entry);
    
    /* Reset locals */
    cg->num_locals = 0;
    cg->num_labels = 0;
    cg->num_vla_lengths = 0;
    cg->num_vla_saves = 0;
    cg->num_vla_jumps = 0;
    cg->break_vla_depth = 0;
    cg->continue_vla_depth = 0;
    
    /* Allocate space for parameters and add to locals */
    for (int i = 0; i < num_params; i++) {
        mcc_ast_node_t *p = func->data.func_decl.params[i];
        if (p->data.param_decl.name) {
            anvil_value_t *param = anvil_func_get_param(cg->current_func, (size_t)i + hidden);
            if (codegen_type_is_record(p->data.param_decl.param_type) && attrs_mode) {
                /* A BYVAL parameter already points at the callee's copy. */
                codegen_add_local(cg, p->data.param_decl.name, param);
                continue;
            }
            if (codegen_type_is_record(p->data.param_decl.param_type)) {
                mcc_type_t *object_type = p->data.param_decl.param_type;
                anvil_abi_value_plan_t plan;
                if (!codegen_abi_plan(cg, object_type, false, &plan))
                    return;

                anvil_value_t *local = anvil_build_alloca(cg->anvil_ctx, codegen_type(cg, object_type), p->data.param_decl.name);
                if (!codegen_abi_unpack(cg, object_type, param, local, &plan))
                    return;
                codegen_debug_variable(cg, p->data.param_decl.name, object_type, local, p->location, (unsigned)i + 1);

                codegen_add_local(cg, p->data.param_decl.name, local);
                continue;
            }
            anvil_value_t *alloca_val = anvil_build_alloca(cg->anvil_ctx, anvil_value_get_type(param), p->data.param_decl.name);
            codegen_store_object(cg, p->data.param_decl.param_type, param, alloca_val);
            codegen_debug_variable(cg, p->data.param_decl.name, p->data.param_decl.param_type, alloca_val, p->location, (unsigned)i + 1);
            
            /* Add parameter to locals by name */
            codegen_add_local(cg, p->data.param_decl.name, alloca_val);
        }
    }
    
    /* Variably modified parameter types (int m[rows][cols]) evaluate their
     * dimensions on entry, after every parameter is addressable. */
    for (int i = 0; i < num_params; i++)
        codegen_vla_bind(cg, func->data.func_decl.params[i]->data.param_decl.param_type);

    /* The entry block keeps the prologue and receives storage for
     * declarations in unreachable code; it branches to the body last. */
    cg->alloca_block = entry;
    anvil_block_t *body = anvil_block_create(cg->current_func, "func.body");
    if (!body) return;
    codegen_set_current_block(cg, body);

    /* Generate body */
    codegen_stmt(cg, func->data.func_decl.body);
    codegen_vla_finish(cg);

    /* A rejected ANVIL builder call yields NULL, and a NULL operand makes
     * the enclosing statement vanish.  Never let that pass silently. */
    if (anvil_ctx_get_last_error(cg->anvil_ctx) != ANVIL_OK) {
        mcc_error_at(cg->mcc_ctx, func->location,
                     "internal code generation error in '%s': %s",
                     func->data.func_decl.name,
                     anvil_ctx_get_error(cg->anvil_ctx));
    }
    
    /* Add implicit return if needed */
    if (!codegen_block_has_terminator(cg)) {
        if (ret_type == anvil_type_void(cg->anvil_ctx) || (hidden && attrs_mode)) {
            anvil_build_ret_void(cg->anvil_ctx);
        } else if (hidden) {
            anvil_build_ret(cg->anvil_ctx, cg->current_result_pointer);
        } else {
            anvil_value_t *zero = NULL;
            if (anvil_type_is_integer(ret_type))
                zero = codegen_const_int_for_type(cg, ret_type, 0);
            else if (anvil_type_is_pointer(ret_type))
                zero = anvil_const_null(cg->anvil_ctx, ret_type);
            else if (anvil_type_is_floating(ret_type))
                zero = anvil_type_size(ret_type) == 4 ? anvil_const_f32(cg->anvil_ctx, 0) : anvil_const_f64(cg->anvil_ctx, 0);

            anvil_build_ret(cg->anvil_ctx, zero);
        }
    }

    codegen_set_current_block(cg, entry);
    /* The entry's jump to the body takes the line of the body's first
     * statement: what the optimizer puts on that edge (a loop's preheader)
     * runs at its start, past the prologue. */
    mcc_ast_node_t *first = func->data.func_decl.body;
    while (first && first->kind == AST_COMPOUND_STMT && first->data.compound_stmt.num_stmts)
        first = first->data.compound_stmt.stmts[0];
    codegen_debug_loc(cg, first ? first->location : func->location);
    anvil_build_br(cg->anvil_ctx, body);
    cg->alloca_block = NULL;

    /* Statements emitted after a jump (to keep nested labels reachable)
     * leave unreachable blocks behind. */
    if (anvil_func_remove_unreachable_blocks(cg->current_func) != ANVIL_OK)
        mcc_error_at(cg->mcc_ctx, func->location,
                     "cannot remove unreachable code in '%s': %s",
                     func->data.func_decl.name,
                     anvil_ctx_get_error(cg->anvil_ctx));
    
    cg->current_func = NULL;
    cg->current_block = NULL;
    cg->current_return_type = NULL;
    cg->current_result_pointer = NULL;
}

bool codegen_object_is_readonly(const mcc_type_t *type)
{
    while (type && type->kind == TYPE_ARRAY && !(type->qualifiers & QUAL_CONST))
        type = type->data.array.element;
    return type && (type->qualifiers & QUAL_CONST) && !(type->qualifiers & QUAL_VOLATILE);
}

size_t codegen_object_alignment(mcc_ast_node_t *var)
{
    /* Within the type's and the target's limits: sema diagnosed both. */
    size_t align = var->data.var_decl.alignment;
    return align ? mcc_object_alignment(var->data.var_decl.var_type, align) : 0;
}

/* The global of file-scope object declaration `var`, declared with `var`'s
 * type unless an earlier declaration declared it. */
static anvil_value_t *declare_global(mcc_codegen_t *cg, mcc_ast_node_t *var, const char **name, anvil_linkage_t *linkage)
{
    mcc_symbol_t *sym = var->data.var_decl.symbol;
    /* A declaration without an initializer (extern, or a tentative
     * definition) declares the object with its complete type, which a
     * later declaration or the end of the unit gives an array of unknown
     * size. */
    mcc_type_t *object = var->data.var_decl.var_type;
    if (sym && !var->data.var_decl.init)
        object = codegen_object_type(cg, sym);
    anvil_type_t *type = codegen_type(cg, object);
    *linkage = var->data.var_decl.is_static || (sym && sym->storage == STORAGE_STATIC) ? ANVIL_LINK_INTERNAL : ANVIL_LINK_EXTERNAL;
    *name = codegen_link_name(sym, var->data.var_decl.name);
    return type ? codegen_get_or_add_global(cg, *name, type, *linkage) : NULL;
}

bool codegen_declare_initialized_global(mcc_codegen_t *cg, mcc_ast_node_t *var)
{
    const char *name;
    anvil_linkage_t linkage;
    return !var->data.var_decl.init || declare_global(cg, var, &name, &linkage);
}

/* Generate code for global variable */
void codegen_global_var(mcc_codegen_t *cg, mcc_ast_node_t *var)
{
    const char *name;
    anvil_linkage_t linkage;
    anvil_value_t *global = declare_global(cg, var, &name, &linkage);
    if (!global)
        return;

    mcc_ast_node_t *init = var->data.var_decl.init;
    if (!var->data.var_decl.is_extern || init)
    {
        for (size_t index = 0; index < cg->num_globals; index++)
        {
            if (cg->globals[index].value != global || cg->globals[index].is_defined)
                continue;

            /* The storage of the type the global was declared with, the
             * initialized definition's, or for a tentative definition the
             * first declaration's (C11 6.9.2p2). */
            if (!anvil_module_add_global(cg->anvil_mod, name, anvil_value_get_type(global), linkage)) {
                mcc_error_at(cg->mcc_ctx, var->location, "cannot define global '%s': %s", var->data.var_decl.name,
                             anvil_ctx_get_error(cg->anvil_ctx));
                return;
            }

            cg->globals[index].is_defined = true;
            codegen_debug_global(cg, var->data.var_decl.name, var->data.var_decl.var_type, global, var->location);
            break;
        }
    }

    if (init) {
        anvil_value_t *constant = codegen_const_initializer(
            cg, var->data.var_decl.var_type, init);
        if (!constant) {
            mcc_error_at(cg->mcc_ctx, init->location,
                         "unsupported or invalid constant initializer for global '%s'",
                         var->data.var_decl.name);
            return;
        }
        anvil_global_set_initializer(global, constant);
    }
    if (codegen_object_is_readonly(var->data.var_decl.var_type) && !var->data.var_decl.is_extern && !anvil_global_set_constant(global, true))
        mcc_error_at(cg->mcc_ctx, var->location, "cannot mark global '%s' constant", var->data.var_decl.name);
    size_t align = var->data.var_decl.is_extern && !init ? 0 : codegen_object_alignment(var);
    if (align && !anvil_global_set_alignment(global, align))
        mcc_error_at(cg->mcc_ctx, var->location, "cannot align global '%s'", var->data.var_decl.name);
}

/* Generate code for any declaration */
void codegen_decl(mcc_codegen_t *cg, mcc_ast_node_t *decl)
{
    if (!decl) return;
    
    switch (decl->kind) {
        case AST_FUNC_DECL:
            codegen_func(cg, decl);
            break;
        case AST_VAR_DECL:
            codegen_global_var(cg, decl);
            break;
        case AST_ENUM_DECL:
            codegen_debug_enum_definition(cg, decl->data.enum_decl.enum_type);
            break;
        case AST_DECL_LIST:
            /* Multiple declarations: int a, b, c; */
            for (size_t i = 0; i < decl->data.decl_list.num_decls; i++) {
                codegen_decl(cg, decl->data.decl_list.decls[i]);
            }
            break;
        default:
            break;
    }
}
