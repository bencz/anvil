/*
 * MCC - Micro C Compiler
 * Code Generator - Main Module
 * 
 * This file contains the public API and core infrastructure
 * for the code generator.
 */

#include "codegen_internal.h"
#include "target.h"

/* ============================================================
 * Architecture Mapping
 * ============================================================ */

/* Use mcc_arch_to_anvil from context.c */

bool codegen_arch_is_darwin(mcc_arch_t arch)
{
    return arch == MCC_ARCH_ARM64_MACOS;
}

static bool codegen_next_capacity(mcc_codegen_t *cg, size_t current,
                                  size_t initial, size_t *next)
{
    if (!cg || !next || initial == 0 || current > SIZE_MAX / 2) {
        if (cg) mcc_fatal(cg->mcc_ctx, "codegen table capacity overflow");
        return false;
    }
    *next = current ? current * 2 : initial;
    return true;
}

/* ============================================================
 * Public API - Create/Destroy
 * ============================================================ */

mcc_codegen_t *mcc_codegen_create(mcc_context_t *ctx, mcc_symtab_t *symtab,
                                   mcc_type_context_t *types)
{
    if (!ctx || !symtab || !types) return NULL;
    mcc_codegen_t *cg = mcc_alloc(ctx, sizeof(mcc_codegen_t));
    if (!cg) return NULL;
    cg->mcc_ctx = ctx;
    cg->symtab = symtab;
    cg->types = types;
    
    /* Target selection must precede all target-sized ANVIL types/modules.
     * Invalid MCC enum values must never become a silent host/x86-64 target. */
    anvil_arch_t target = mcc_arch_to_anvil(ctx->options.arch);
    if (target == ANVIL_ARCH_NONE) {
        mcc_error(ctx, "invalid target architecture '%s'",
                  mcc_arch_name(ctx->options.arch));
        return NULL;
    }
    cg->anvil_ctx = anvil_ctx_create_for_target(target);
    if (!cg->anvil_ctx) {
        mcc_fatal(ctx, "Failed to create ANVIL context");
        return NULL;
    }
    if (ctx->options.dump_mir)
        anvil_ctx_set_mir_dump(cg->anvil_ctx, stderr);
    
    return cg;
}

void mcc_codegen_destroy(mcc_codegen_t *cg)
{
    if (cg && cg->anvil_ctx) {
        anvil_ctx_destroy(cg->anvil_ctx);
    }
}

/* ============================================================
 * Public API - Configuration
 * ============================================================ */

bool mcc_codegen_set_target(mcc_codegen_t *cg, mcc_arch_t arch)
{
    if (!cg || !cg->anvil_ctx) return false;
    anvil_arch_t target = mcc_arch_to_anvil(arch);
    if (target == ANVIL_ARCH_NONE) {
        mcc_error(cg->mcc_ctx, "invalid target architecture '%s'",
                  mcc_arch_name(arch));
        return false;
    }
    if (anvil_ctx_get_target(cg->anvil_ctx) != target) {
        anvil_error_t err = anvil_ctx_set_target(cg->anvil_ctx, target);
        if (err != ANVIL_OK) {
            mcc_error(cg->mcc_ctx, "failed to select ANVIL target: %s",
                      anvil_ctx_get_error(cg->anvil_ctx));
            return false;
        }
    }

    /* Select the object ABI before creating any target-dependent IR. */
    anvil_abi_t abi = mcc_target_model(arch)->abi;
    anvil_error_t err = anvil_ctx_set_abi(cg->anvil_ctx, abi);
    if (err != ANVIL_OK)
    {
        mcc_error(cg->mcc_ctx, "failed to select ANVIL ABI: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
    }

    /* How code reaches symbols (shared object, PIE or static). */
    if (cg->mcc_ctx->options.reloc_model &&
        anvil_ctx_set_reloc_model(cg->anvil_ctx, (anvil_reloc_model_t)cg->mcc_ctx->options.reloc_model) != ANVIL_OK) {
        mcc_error(cg->mcc_ctx, "cannot produce the requested position-independence: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
    }

    /* The CPU model decides which instructions the backend may use. */
    const char *cpu_name = cg->mcc_ctx->options.cpu;
    if (cpu_name) {
        anvil_cpu_model_t cpu;
        if (!anvil_cpu_model_lookup(target, cpu_name, &cpu)) {
            mcc_error(cg->mcc_ctx, "unknown CPU model '%s' for %s", cpu_name, mcc_arch_name(arch));
            return false;
        }
        if (anvil_ctx_set_cpu(cg->anvil_ctx, cpu) != ANVIL_OK) {
            mcc_error(cg->mcc_ctx, "cannot use CPU model '%s': %s", cpu_name, anvil_ctx_get_error(cg->anvil_ctx));
            return false;
        }
    }

    return true;
}

void mcc_codegen_set_opt_level(mcc_codegen_t *cg, mcc_opt_level_t level)
{
    /* Map MCC optimization level to ANVIL optimization level */
    anvil_opt_level_t anvil_level;
    switch (level) {
        case MCC_OPT_NONE:       anvil_level = ANVIL_OPT_NONE; break;
        case MCC_OPT_DEBUG:      anvil_level = ANVIL_OPT_DEBUG; break;
        case MCC_OPT_BASIC:      anvil_level = ANVIL_OPT_BASIC; break;
        case MCC_OPT_STANDARD:   anvil_level = ANVIL_OPT_STANDARD; break;
        case MCC_OPT_AGGRESSIVE: anvil_level = ANVIL_OPT_AGGRESSIVE; break;
        default:                 anvil_level = ANVIL_OPT_NONE; break;
    }
    
    anvil_ctx_set_opt_level(cg->anvil_ctx, anvil_level);
    cg->opt_level = level;
}

/* ============================================================
 * Local Variable Management
 * ============================================================ */

anvil_value_t *codegen_find_local(mcc_codegen_t *cg, const char *name)
{
    if (!name) return NULL;
    /* The most recently introduced binding is the innermost C scope. */
    for (size_t i = cg->num_locals; i > 0; i--) {
        size_t index = i - 1;
        if (cg->locals[index].name &&
            strcmp(cg->locals[index].name, name) == 0) {
            return cg->locals[index].value;
        }
    }
    return NULL;
}

void codegen_add_local(mcc_codegen_t *cg, const char *name, anvil_value_t *value)
{
    if (cg->num_locals >= cg->cap_locals) {
        size_t new_cap;
        if (!codegen_next_capacity(cg, cg->cap_locals, 16, &new_cap)) return;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->locals,
            cg->cap_locals, new_cap, sizeof(cg->locals[0]));
        if (!grown) return;
        cg->locals = grown;
        cg->cap_locals = new_cap;
    }
    cg->locals[cg->num_locals].name = name;
    cg->locals[cg->num_locals].value = value;
    cg->num_locals++;
}

/* ============================================================
 * Global Variable Management
 * ============================================================ */

anvil_value_t *codegen_find_global(mcc_codegen_t *cg, const char *name)
{
    if (!name) return NULL;
    for (size_t i = 0; i < cg->num_globals; i++) {
        if (cg->globals[i].name && strcmp(cg->globals[i].name, name) == 0) {
            return cg->globals[i].value;
        }
    }
    return NULL;
}

const char *codegen_link_name(const mcc_symbol_t *sym, const char *name)
{
    return sym && sym->link_name ? sym->link_name : name;
}

anvil_linkage_t codegen_symbol_linkage(const mcc_symbol_t *sym)
{
    return sym && sym->storage == STORAGE_STATIC
        ? ANVIL_LINK_INTERNAL : ANVIL_LINK_EXTERNAL;
}

anvil_value_t *codegen_get_or_add_global(mcc_codegen_t *cg, const char *name, anvil_type_t *type, anvil_linkage_t linkage)
{
    /* Check if already exists */
    anvil_value_t *existing = codegen_find_global(cg, name);
    if (existing) return existing;
    
    /* Referencing a symbol does not define storage for it. A later source
     * definition upgrades this declaration through the module API. */
    anvil_value_t *global = anvil_module_declare_global(cg->anvil_mod, name, type, linkage);
    if (!global) return NULL;
    
    /* Add to cache */
    if (cg->num_globals >= cg->cap_globals) {
        size_t new_cap;
        if (!codegen_next_capacity(cg, cg->cap_globals, 8, &new_cap)) return NULL;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->globals,
            cg->cap_globals, new_cap, sizeof(cg->globals[0]));
        if (!grown) return NULL;
        cg->globals = grown;
        cg->cap_globals = new_cap;
    }
    cg->globals[cg->num_globals].name = name;
    cg->globals[cg->num_globals].value = global;
    cg->globals[cg->num_globals].is_defined = false;
    cg->num_globals++;
    
    return global;
}

/* ============================================================
 * String Literal Management
 * ============================================================ */

anvil_value_t *codegen_get_string_literal(mcc_codegen_t *cg, const char *str)
{
    /* Check if already exists */
    for (size_t i = 0; i < cg->num_strings; i++) {
        if (strcmp(cg->strings[i].str, str) == 0) {
            return cg->strings[i].value;
        }
    }
    
    /* Create string constant */
    anvil_value_t *strval = anvil_const_string(cg->anvil_ctx, str);
    if (!strval) return NULL;
    
    /* Add to pool */
    if (cg->num_strings >= cg->cap_strings) {
        size_t new_cap;
        if (!codegen_next_capacity(cg, cg->cap_strings, 8, &new_cap)) return NULL;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->strings,
            cg->cap_strings, new_cap, sizeof(cg->strings[0]));
        if (!grown) return NULL;
        cg->strings = grown;
        cg->cap_strings = new_cap;
    }
    cg->strings[cg->num_strings].str = str;
    cg->strings[cg->num_strings].value = strval;
    cg->num_strings++;
    
    return strval;
}

/* ============================================================
 * Label Management
 * ============================================================ */

anvil_block_t *codegen_get_label_block(mcc_codegen_t *cg, const char *name)
{
    for (size_t i = 0; i < cg->num_labels; i++) {
        if (strcmp(cg->labels[i].name, name) == 0) {
            return cg->labels[i].block;
        }
    }
    
    /* Create new block */
    anvil_block_t *block = anvil_block_create(cg->current_func, name);
    if (!block) return NULL;
    
    if (cg->num_labels >= cg->cap_labels) {
        size_t new_cap;
        if (!codegen_next_capacity(cg, cg->cap_labels, 8, &new_cap)) return NULL;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->labels,
            cg->cap_labels, new_cap, sizeof(cg->labels[0]));
        if (!grown) return NULL;
        cg->labels = grown;
        cg->cap_labels = new_cap;
    }
    cg->labels[cg->num_labels].name = name;
    cg->labels[cg->num_labels].block = block;
    cg->num_labels++;
    
    return block;
}

/* ============================================================
 * Block Management
 * ============================================================ */

anvil_value_t *codegen_entry_alloca(mcc_codegen_t *cg, anvil_type_t *type,
                                    const char *name)
{
    if (!cg->alloca_block)
        return anvil_build_alloca(cg->anvil_ctx, type, name);
    anvil_block_t *resume = cg->current_block;
    codegen_set_current_block(cg, cg->alloca_block);
    anvil_value_t *storage = anvil_build_alloca(cg->anvil_ctx, type, name);
    codegen_set_current_block(cg, resume);
    return storage;
}

void codegen_set_current_block(mcc_codegen_t *cg, anvil_block_t *block)
{
    cg->current_block = block;
    anvil_set_insert_point(cg->anvil_ctx, block);
}

bool codegen_block_has_terminator(mcc_codegen_t *cg)
{
    if (!cg || !cg->current_block) return false;
    return anvil_block_has_terminator(cg->current_block);
}

/* ============================================================
 * Function Management
 * ============================================================ */

anvil_func_t *codegen_find_func(mcc_codegen_t *cg, mcc_symbol_t *sym)
{
    for (size_t i = 0; i < cg->num_funcs; i++) {
        if (cg->funcs[i].sym == sym) {
            return cg->funcs[i].func;
        }
    }
    return NULL;
}

void codegen_add_func(mcc_codegen_t *cg, mcc_symbol_t *sym, anvil_func_t *func)
{
    if (cg->num_funcs >= cg->cap_funcs) {
        size_t new_cap;
        if (!codegen_next_capacity(cg, cg->cap_funcs, 16, &new_cap)) return;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->funcs,
            cg->cap_funcs, new_cap, sizeof(cg->funcs[0]));
        if (!grown) return;
        cg->funcs = grown;
        cg->cap_funcs = new_cap;
    }
    cg->funcs[cg->num_funcs].sym = sym;
    cg->funcs[cg->num_funcs].func = func;
    cg->num_funcs++;
}

anvil_func_t *codegen_get_or_declare_func(mcc_codegen_t *cg, mcc_symbol_t *sym)
{
    /* Check if already declared */
    anvil_func_t *func = codegen_find_func(cg, sym);
    if (func) return func;
    
    /* Create function type */
    anvil_type_t *func_type = codegen_type(cg, sym->type);
    
    /* Declare the function with its final linkage: a static function used
     * before its definition must not be declared external first. */
    func = anvil_func_declare_linkage(cg->anvil_mod,
                                      codegen_link_name(sym, sym->name),
                                      func_type, codegen_symbol_linkage(sym));
    codegen_add_func(cg, sym, func);
    
    return func;
}

/* ============================================================
 * Public API - Code Generation
 * ============================================================ */

bool mcc_codegen_generate(mcc_codegen_t *cg, mcc_ast_node_t *ast)
{
    if (!ast || ast->kind != AST_TRANSLATION_UNIT) {
        return false;
    }
    
    /* Create module */
    cg->anvil_mod = anvil_module_create(cg->anvil_ctx, "mcc_output");
    
    /* Generate code for all declarations */
    for (size_t i = 0; i < ast->data.translation_unit.num_decls; i++) {
        codegen_decl(cg, ast->data.translation_unit.decls[i]);
    }
    
    return !mcc_has_errors(cg->mcc_ctx);
}

bool mcc_codegen_add_ast(mcc_codegen_t *cg, mcc_ast_node_t *ast)
{
    if (!ast || ast->kind != AST_TRANSLATION_UNIT) {
        return false;
    }
    
    /* Create module if not already created */
    if (!cg->anvil_mod) {
        cg->anvil_mod = anvil_module_create(cg->anvil_ctx, "mcc_output");
    }
    
    /* Generate code for all declarations in this AST */
    for (size_t i = 0; i < ast->data.translation_unit.num_decls; i++) {
        codegen_decl(cg, ast->data.translation_unit.decls[i]);
    }
    
    return !mcc_has_errors(cg->mcc_ctx);
}

bool mcc_codegen_finalize(mcc_codegen_t *cg)
{
    /* Currently nothing special to do - module is ready for codegen */
    /* Future: could add link-time optimizations, symbol resolution checks, etc. */
    return !mcc_has_errors(cg->mcc_ctx);
}

char *mcc_codegen_get_output(mcc_codegen_t *cg, size_t *len)
{
    if (!cg->anvil_mod) {
        *len = 0;
        return NULL;
    }
    
    /* Generate code */
    char *output = NULL;
    anvil_error_t err = anvil_module_codegen(cg->anvil_mod, &output, len);
    if (err != ANVIL_OK) {
        mcc_error(cg->mcc_ctx, "ANVIL code generation failed: %s",
                  anvil_ctx_get_error(cg->anvil_ctx));
        *len = 0;
        return NULL;
    }
    
    return output;
}

/* ============================================================
 * Public API Wrappers (for backward compatibility)
 * ============================================================ */

anvil_type_t *mcc_codegen_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    return codegen_type(cg, type);
}

anvil_value_t *mcc_codegen_expr(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    return codegen_expr(cg, expr);
}

anvil_value_t *mcc_codegen_lvalue(mcc_codegen_t *cg, mcc_ast_node_t *expr)
{
    return codegen_lvalue(cg, expr);
}

void mcc_codegen_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_stmt(cg, stmt);
}

void mcc_codegen_compound_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_compound_stmt(cg, stmt);
}

void mcc_codegen_if_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_if_stmt(cg, stmt);
}

void mcc_codegen_while_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_while_stmt(cg, stmt);
}

void mcc_codegen_do_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_do_stmt(cg, stmt);
}

void mcc_codegen_for_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_for_stmt(cg, stmt);
}

void mcc_codegen_switch_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_switch_stmt(cg, stmt);
}

void mcc_codegen_return_stmt(mcc_codegen_t *cg, mcc_ast_node_t *stmt)
{
    codegen_return_stmt(cg, stmt);
}

void mcc_codegen_func(mcc_codegen_t *cg, mcc_ast_node_t *func)
{
    codegen_func(cg, func);
}

void mcc_codegen_global_var(mcc_codegen_t *cg, mcc_ast_node_t *var)
{
    codegen_global_var(cg, var);
}

void mcc_codegen_decl(mcc_codegen_t *cg, mcc_ast_node_t *decl)
{
    codegen_decl(cg, decl);
}
