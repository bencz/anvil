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

bool codegen_little_endian(mcc_codegen_t *cg)
{
    return anvil_ctx_get_arch_info(cg->anvil_ctx)->endian == ANVIL_ENDIAN_LITTLE;
}

bool codegen_next_capacity(mcc_codegen_t *cg, size_t current,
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
    anvil_error_t error;
    cg->anvil_ctx = anvil_ctx_create_for_target(target, &error);
    if (!cg->anvil_ctx) {
        mcc_fatal(ctx, "Failed to create ANVIL context: %s", anvil_error_string(error));
        return NULL;
    }
    if (ctx->options.dump_mir)
        anvil_ctx_set_mir_dump(cg->anvil_ctx, stderr);
    anvil_ctx_set_fp_environment_access(cg->anvil_ctx, ctx->options.fp_environment_access);
    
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

bool mcc_codegen_apply_reloc_model(anvil_ctx_t *anvil, const mcc_options_t *options)
{
    if (options->reloc_model)
        return anvil_ctx_set_reloc_model(anvil, (anvil_reloc_model_t)options->reloc_model) == ANVIL_OK;
    if (options->host_reloc_model && anvil_ctx_set_reloc_model(anvil, (anvil_reloc_model_t)options->host_reloc_model) != ANVIL_OK)
        anvil_ctx_clear_error(anvil);
    return true;
}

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

    /* Select the object ABI before creating any target-dependent IR: the
     * target name's linkage for the options' architecture. */
    anvil_abi_t abi = arch == cg->mcc_ctx->options.arch ? mcc_target_abi(cg->mcc_ctx) : mcc_target_model(arch)->abi;
    anvil_error_t err = anvil_ctx_set_abi(cg->anvil_ctx, abi);
    if (err != ANVIL_OK)
    {
        mcc_error(cg->mcc_ctx, "failed to select ANVIL ABI: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
    }

    if (!mcc_codegen_apply_reloc_model(cg->anvil_ctx, &cg->mcc_ctx->options)) {
        mcc_error(cg->mcc_ctx, "cannot produce the requested position-independence: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
    }

    /* The CPU model decides which instructions the backend may use. */
    const char *cpu_name = cg->mcc_ctx->options.cpu;
    if (cpu_name && anvil_ctx_set_cpu_by_name(cg->anvil_ctx, cpu_name) != ANVIL_OK) {
        mcc_error(cg->mcc_ctx, "cannot use CPU '%s' for %s: %s", cpu_name, mcc_arch_name(arch), anvil_ctx_get_error(cg->anvil_ctx));
        return false;
    }
    if (anvil_ctx_set_vector_width_limit(cg->anvil_ctx, cg->mcc_ctx->options.vector_width_limit) != ANVIL_OK) {
        mcc_error(cg->mcc_ctx, "cannot limit the vector width to %zu bytes", cg->mcc_ctx->options.vector_width_limit);
        return false;
    }
    if (anvil_ctx_set_scheduling(cg->anvil_ctx, (anvil_schedule_mode_t)cg->mcc_ctx->options.scheduling) != ANVIL_OK) {
        mcc_error(cg->mcc_ctx, "cannot set the scheduling mode: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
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
    for (int pass = 0; pass < ANVIL_PASS_COUNT; pass++) {
        if (cg->mcc_ctx->options.disabled_passes & (UINT64_C(1) << pass))
            anvil_pass_manager_disable(anvil_ctx_get_pass_manager(cg->anvil_ctx), (anvil_pass_id_t)pass);
    }
}

/* ============================================================
 * Local Variable Management
 * ============================================================ */

static anvil_value_t *codegen_find_local(mcc_codegen_t *cg, const char *name)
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

anvil_value_t *codegen_find_local_object(mcc_codegen_t *cg, const mcc_symbol_t *sym, const char *name)
{
    if (sym && (sym->kind == SYM_FUNC || sym->kind == SYM_ENUM_CONST || (sym->kind == SYM_VAR && sym->storage == STORAGE_EXTERN)))
        return NULL;
    return codegen_find_local(cg, name);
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
    sym = mcc_symbol_entity(sym);
    return sym && sym->link_name ? sym->link_name : name;
}

mcc_type_t *codegen_object_type(mcc_codegen_t *cg, const mcc_symbol_t *sym)
{
    if (!mcc_type_is_unsized_array(sym->type))
        return sym->type;
    mcc_type_t *type = mcc_type_through_typedefs(sym->type);
    /* A block-scope extern, or a file-scope declaration before the one
     * that sizes the array: the declaration it links to, else the
     * file-scope symbol, holds the composite.  A block-scope object without
     * linkage names another object. */
    mcc_symbol_t *file = sym->entity ? sym->entity : mcc_symtab_lookup(cg->symtab, sym->name);
    if (file != sym && sym->storage != STORAGE_EXTERN)
        return sym->type;
    mcc_type_t *composite = file && file->kind == SYM_VAR ? mcc_type_through_typedefs(file->type) : NULL;
    if (composite && composite->kind == TYPE_ARRAY && !mcc_type_is_unsized_array(composite) && mcc_type_is_compatible(composite, type))
        return file->type;
    return sym->type;
}

mcc_type_t *codegen_expr_object_type(mcc_codegen_t *cg, const mcc_ast_node_t *expr)
{
    const mcc_symbol_t *sym = expr->kind == AST_IDENT_EXPR ? expr->data.ident_expr.symbol : NULL;
    return sym && sym->kind == SYM_VAR && mcc_type_is_unsized_array(expr->type) ? codegen_object_type(cg, sym) : expr->type;
}

anvil_linkage_t codegen_symbol_linkage(const mcc_symbol_t *sym)
{
    return mcc_symbol_links_internally(sym) ? ANVIL_LINK_INTERNAL : ANVIL_LINK_EXTERNAL;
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
    
    /* Create string constant, its bytes of the target's plain char */
    anvil_type_t *element = codegen_type(cg, mcc_type_char(cg->types));
    anvil_value_t *strval = element ? anvil_const_string_of(cg->anvil_ctx, element, str) : NULL;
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

size_t codegen_label_index(mcc_codegen_t *cg, const char *name)
{
    for (size_t i = 0; i < cg->num_labels; i++) {
        if (strcmp(cg->labels[i].name, name) == 0) {
            return i;
        }
    }

    /* Create new block */
    anvil_block_t *block = anvil_block_create(cg->current_func, name);
    if (!block) return SIZE_MAX;

    if (cg->num_labels >= cg->cap_labels) {
        size_t new_cap;
        if (!codegen_next_capacity(cg, cg->cap_labels, 8, &new_cap)) return SIZE_MAX;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->labels,
            cg->cap_labels, new_cap, sizeof(cg->labels[0]));
        if (!grown) return SIZE_MAX;
        cg->labels = grown;
        cg->cap_labels = new_cap;
    }
    cg->labels[cg->num_labels].name = name;
    cg->labels[cg->num_labels].block = block;
    cg->labels[cg->num_labels].reached = false;
    cg->labels[cg->num_labels].vla_decls = NULL;
    cg->labels[cg->num_labels].num_vla_decls = 0;
    return cg->num_labels++;
}

anvil_block_t *codegen_get_label_block(mcc_codegen_t *cg, const char *name)
{
    size_t index = codegen_label_index(cg, name);
    return index == SIZE_MAX ? NULL : cg->labels[index].block;
}

/* ============================================================
 * Block Management
 * ============================================================ */

anvil_value_t *codegen_entry_alloca(mcc_codegen_t *cg, anvil_type_t *type,
                                    const char *name)
{
    return codegen_entry_alloca_aligned(cg, type, 0, name);
}

anvil_value_t *codegen_entry_alloca_aligned(mcc_codegen_t *cg, anvil_type_t *type, size_t align, const char *name)
{
    if (!cg->alloca_block)
        return anvil_build_alloca_aligned(cg->anvil_ctx, type, align, name);
    anvil_block_t *resume = cg->current_block;
    codegen_set_current_block(cg, cg->alloca_block);
    anvil_value_t *storage = anvil_build_alloca_aligned(cg->anvil_ctx, type, align, name);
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

/* The table entry of the function `sym` names: its own, else that of
 * another symbol of its link name (one external name is one function of
 * the module).  False when the function is not declared yet. */
static bool codegen_find_func(mcc_codegen_t *cg, const mcc_symbol_t *sym, size_t *index)
{
    for (size_t i = 0; i < cg->num_funcs; i++) {
        if (cg->funcs[i].sym == sym) {
            *index = i;
            return true;
        }
    }
    const char *link = codegen_link_name(sym, sym->name);
    for (size_t i = 0; i < cg->num_funcs; i++) {
        const mcc_symbol_t *other = cg->funcs[i].sym;
        if (strcmp(codegen_link_name(other, other->name), link) == 0) {
            *index = i;
            return true;
        }
    }
    return false;
}

/* Add function mapping: `sym` names `func`, declared with `type`. */
static void codegen_add_func(mcc_codegen_t *cg, mcc_symbol_t *sym, anvil_func_t *func, anvil_type_t *type)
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
    cg->funcs[cg->num_funcs].type = type;
    cg->num_funcs++;
}

/* Standard library routines whose behaviour C fixes; their names are
 * reserved (C11 7.1.3), so unless builtins are off a declaration of one
 * with the standard shape is that routine.  `signature` classifies the
 * result, then each parameter: v void, i integer, p pointer, d double,
 * f float.  Clearing an effect asserts it of every call; a read an
 * invalid argument can send astray keeps MAY_TRAP, returning a pointer
 * into an argument keeps CAPTURE_POINTERS.  `arguments_only` asserts that
 * the routine touches no memory but what its pointer arguments point into
 * (the string routines; the character classes read the locale's tables,
 * and the routines setting errno write it). */
#define LIBRARY_READS (ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_MAY_TRAP)
#define LIBRARY_FINDS (LIBRARY_READS | ANVIL_EFFECT_CAPTURE_POINTERS)
#define LIBRARY_WRITES (LIBRARY_FINDS | ANVIL_EFFECT_WRITE_MEMORY)

static const struct {
    const char *name;
    const char *signature;
    unsigned effects;
    bool sets_errno;
    bool returns;
    bool arguments_only;
} library_routines[] = {
    {"abs", "ii", 0, false, true, false},
    {"labs", "ii", 0, false, true, false},
    {"llabs", "ii", 0, false, true, false},
    {"fabs", "dd", 0, false, true, false},
    {"fabsf", "ff", 0, false, true, false},
    {"floor", "dd", 0, false, true, false},
    {"floorf", "ff", 0, false, true, false},
    {"ceil", "dd", 0, false, true, false},
    {"ceilf", "ff", 0, false, true, false},
    {"trunc", "dd", 0, false, true, false},
    {"truncf", "ff", 0, false, true, false},
    {"round", "dd", 0, false, true, false},
    {"roundf", "ff", 0, false, true, false},
    {"copysign", "ddd", 0, false, true, false},
    {"copysignf", "fff", 0, false, true, false},
    {"fmin", "ddd", 0, false, true, false},
    {"fminf", "fff", 0, false, true, false},
    {"fmax", "ddd", 0, false, true, false},
    {"fmaxf", "fff", 0, false, true, false},
    {"sqrt", "dd", 0, true, true, false},
    {"sqrtf", "ff", 0, true, true, false},
    {"cbrt", "dd", 0, true, true, false},
    {"hypot", "ddd", 0, true, true, false},
    {"exp", "dd", 0, true, true, false},
    {"expf", "ff", 0, true, true, false},
    {"exp2", "dd", 0, true, true, false},
    {"log", "dd", 0, true, true, false},
    {"logf", "ff", 0, true, true, false},
    {"log2", "dd", 0, true, true, false},
    {"log10", "dd", 0, true, true, false},
    {"pow", "ddd", 0, true, true, false},
    {"powf", "fff", 0, true, true, false},
    {"fmod", "ddd", 0, true, true, false},
    {"fmodf", "fff", 0, true, true, false},
    {"sin", "dd", 0, true, true, false},
    {"sinf", "ff", 0, true, true, false},
    {"cos", "dd", 0, true, true, false},
    {"cosf", "ff", 0, true, true, false},
    {"tan", "dd", 0, true, true, false},
    {"tanf", "ff", 0, true, true, false},
    {"asin", "dd", 0, true, true, false},
    {"asinf", "ff", 0, true, true, false},
    {"acos", "dd", 0, true, true, false},
    {"acosf", "ff", 0, true, true, false},
    {"atan", "dd", 0, true, true, false},
    {"atanf", "ff", 0, true, true, false},
    {"atan2", "ddd", 0, true, true, false},
    {"atan2f", "fff", 0, true, true, false},
    {"sinh", "dd", 0, true, true, false},
    {"cosh", "dd", 0, true, true, false},
    {"tanh", "dd", 0, true, true, false},
    /* The character classes read the current locale's tables (and index
     * them with the argument). */
    {"isalnum", "ii", LIBRARY_READS, false, true, false},
    {"isalpha", "ii", LIBRARY_READS, false, true, false},
    {"iscntrl", "ii", LIBRARY_READS, false, true, false},
    {"isdigit", "ii", LIBRARY_READS, false, true, false},
    {"isgraph", "ii", LIBRARY_READS, false, true, false},
    {"islower", "ii", LIBRARY_READS, false, true, false},
    {"isprint", "ii", LIBRARY_READS, false, true, false},
    {"ispunct", "ii", LIBRARY_READS, false, true, false},
    {"isspace", "ii", LIBRARY_READS, false, true, false},
    {"isupper", "ii", LIBRARY_READS, false, true, false},
    {"isxdigit", "ii", LIBRARY_READS, false, true, false},
    {"tolower", "ii", LIBRARY_READS, false, true, false},
    {"toupper", "ii", LIBRARY_READS, false, true, false},
    {"strlen", "ip", LIBRARY_READS, false, true, true},
    {"strcmp", "ipp", LIBRARY_READS, false, true, true},
    {"strncmp", "ippi", LIBRARY_READS, false, true, true},
    {"memcmp", "ippi", LIBRARY_READS, false, true, true},
    {"memcpy", "pppi", LIBRARY_WRITES, false, true, true},
    {"memmove", "pppi", LIBRARY_WRITES, false, true, true},
    {"memset", "ppii", LIBRARY_WRITES, false, true, true},
    {"strspn", "ipp", LIBRARY_READS, false, true, true},
    {"strcspn", "ipp", LIBRARY_READS, false, true, true},
    {"strchr", "ppi", LIBRARY_FINDS, false, true, true},
    {"strrchr", "ppi", LIBRARY_FINDS, false, true, true},
    {"memchr", "ppii", LIBRARY_FINDS, false, true, true},
    {"strstr", "ppp", LIBRARY_FINDS, false, true, true},
    {"strpbrk", "ppp", LIBRARY_FINDS, false, true, true},
    {"abort", "v", ANVIL_EFFECT_ALL, false, false, false},
    {"exit", "vi", ANVIL_EFFECT_ALL, false, false, false},
    {"_Exit", "vi", ANVIL_EFFECT_ALL, false, false, false},
    {"quick_exit", "vi", ANVIL_EFFECT_ALL, false, false, false},
    {"longjmp", "vpi", ANVIL_EFFECT_ALL, false, false, false},
};

#undef LIBRARY_READS
#undef LIBRARY_FINDS
#undef LIBRARY_WRITES

anvil_op_t codegen_memory_operation(mcc_memory_routine_t routine)
{
    switch (routine) {
    case MCC_MEMORY_COPY:
        return ANVIL_OP_MEM_COPY;
    case MCC_MEMORY_MOVE:
        return ANVIL_OP_MEM_MOVE;
    case MCC_MEMORY_FILL:
        return ANVIL_OP_MEM_FILL;
    case MCC_MEMORY_COMPARE:
        return ANVIL_OP_MEM_COMPARE;
    default:
        return ANVIL_OP_NOP;
    }
}

/* The module: with -g its first debug file is the first input, the unit's
 * primary source file; the C library's routines are its block operations'. */
static bool codegen_create_module(mcc_codegen_t *cg)
{
    cg->anvil_mod = anvil_module_create(cg->anvil_ctx, "mcc_output");
    const mcc_options_t *options = &cg->mcc_ctx->options;
    if (cg->anvil_mod && options->debug_info && options->num_input_files)
        anvil_module_add_debug_file(cg->anvil_mod, options->input_files[0], options->debug_directory);
    codegen_debug_module(cg);
    /* The C library provides the memory routines even freestanding, as GCC and clang assume; a slow one stays
     * unregistered (mcc_target_model_t). */
    bool slow_move = mcc_target_model(options->arch)->slow_library_move;
    for (int routine = 0; cg->anvil_mod && routine < MCC_MEMORY_NONE; routine++) {
        if (routine == MCC_MEMORY_MOVE && slow_move)
            continue;
        if (!anvil_module_set_mem_routine(cg->anvil_mod, codegen_memory_operation((mcc_memory_routine_t)routine),
                                          mcc_memory_routine_name((mcc_memory_routine_t)routine)))
            return false;
    }
    return cg->anvil_mod != NULL;
}

static bool codegen_signature_letter_matches(char letter, mcc_type_t *type)
{
    type = mcc_type_through_typedefs(type);
    if (!type)
        return false;
    switch (letter)
    {
    case 'v':
        return type->kind == TYPE_VOID;
    case 'i':
        return mcc_type_is_integer(type) && type->kind != TYPE_BOOL;
    case 'p':
        return mcc_type_is_pointer(type);
    case 'd':
        return type->kind == TYPE_DOUBLE;
    case 'f':
        return type->kind == TYPE_FLOAT;
    default:
        return false;
    }
}

/* The row of library_routines named `name`, or -1. */
static int codegen_library_routine_index(const char *name)
{
    for (size_t routine = 0; name && routine < sizeof(library_routines) / sizeof(library_routines[0]); routine++)
        if (strcmp(library_routines[routine].name, name) == 0)
            return (int)routine;
    return -1;
}

/* Whether `function` has the shape `letter` classifies (library_routines). */
static bool codegen_signature_matches(const char *letter, mcc_type_t *function)
{
    if (!codegen_signature_letter_matches(*letter++, function->data.function.return_type))
        return false;
    mcc_func_param_t *param = function->data.function.params;
    while (*letter && param && codegen_signature_letter_matches(*letter, param->type))
    {
        letter++;
        param = param->next;
    }
    return !*letter && !param;
}

/* The library routine an external function symbol declares, or -1. */
static int codegen_library_routine(mcc_codegen_t *cg, const mcc_symbol_t *sym)
{
    mcc_type_t *function = sym ? mcc_type_through_typedefs(sym->type) : NULL;
    if (cg->mcc_ctx->options.no_builtin || !function || function->kind != TYPE_FUNCTION || function->data.function.is_variadic ||
        codegen_symbol_linkage(sym) != ANVIL_LINK_EXTERNAL || sym->is_defined)
        return -1;
    int routine = codegen_library_routine_index(sym->name);
    return routine >= 0 && codegen_signature_matches(library_routines[routine].signature, function) ? routine : -1;
}

mcc_memory_routine_t codegen_memory_routine_of(mcc_codegen_t *cg, const mcc_symbol_t *sym, bool *mismatch)
{
    *mismatch = false;
    mcc_memory_routine_t builtin = sym ? mcc_memory_routine_find(sym->name, true) : MCC_MEMORY_NONE;
    if (builtin == MCC_MEMORY_NONE)
        return mcc_memory_routine_find(codegen_library_routine_name(cg, sym), false);
    mcc_type_t *function = mcc_type_through_typedefs(sym->type);
    int routine = codegen_library_routine_index(mcc_memory_routine_name(builtin));
    *mismatch = !function || function->kind != TYPE_FUNCTION || function->data.function.is_variadic || routine < 0 ||
                !codegen_signature_matches(library_routines[routine].signature, function);
    return *mismatch ? MCC_MEMORY_NONE : builtin;
}

const char *codegen_library_routine_name(mcc_codegen_t *cg, const mcc_symbol_t *sym)
{
    int routine = codegen_library_routine(cg, sym);
    return routine < 0 ? NULL : library_routines[routine].name;
}

/* Whether a call of the function `sym` may return: not when it is declared
 * _Noreturn (or noreturn) or is a C library routine that never does. */
static bool codegen_function_returns(mcc_codegen_t *cg, const mcc_symbol_t *sym)
{
    if (sym->is_noreturn || mcc_symbol_entity(sym)->is_noreturn)
        return false;
    int routine = codegen_library_routine(cg, sym);
    return routine < 0 || library_routines[routine].returns;
}

bool codegen_call_returns_twice(mcc_ast_node_t *callee)
{
    /* The C library's functions that return a second time into their
     * caller's frame (as GCC and clang recognize them by name). */
    static const char *const names[] = {"setjmp", "_setjmp", "__setjmp", "sigsetjmp", "__sigsetjmp", "savectx", "vfork", "getcontext"};
    const mcc_symbol_t *sym = callee && callee->kind == AST_IDENT_EXPR ? callee->data.ident_expr.symbol : NULL;
    if (!sym || sym->kind != SYM_FUNC || sym->is_defined || !sym->name)
        return false;
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(sym->name, names[i]) == 0)
            return true;
    return false;
}

void codegen_mark_function(mcc_codegen_t *cg, anvil_func_t *func, const mcc_symbol_t *sym)
{
    if (!func || !sym)
        return;
    /* ANVIL lays the paths to its calls out of the way. */
    if (!codegen_function_returns(cg, sym))
        anvil_func_set_noreturn(func, true);
    if (sym->is_cold || mcc_symbol_entity(sym)->is_cold)
        anvil_func_set_cold(func, true);
    /* GCC's const and pure promise a call that only computes its result
     * and returns: a const one reads no memory, a pure one reads any but
     * writes none.  Either may return a pointer it was given, and may
     * fault where its arguments are invalid, so a guarded call is not run
     * ahead of its guard. */
    const mcc_symbol_t *entity = mcc_symbol_entity(sym);
    unsigned computes = ANVIL_EFFECT_CAPTURE_POINTERS | ANVIL_EFFECT_MAY_TRAP;
    if (sym->is_const_call || entity->is_const_call)
        anvil_func_set_effects(func, computes);
    else if (sym->is_pure || entity->is_pure)
        anvil_func_set_effects(func, computes | ANVIL_EFFECT_READ_MEMORY);
}

/* The type the first declaration of the function `sym` takes: its
 * definition's when the unit defines it (the definition then gives that
 * declaration its body); for a function without a prototype, the type of
 * the call declaring it (`call`); else the symbol's type. */
static anvil_type_t *codegen_declaration_type(mcc_codegen_t *cg, const mcc_symbol_t *sym, anvil_type_t *call)
{
    mcc_ast_node_t *definition = sym->is_defined ? sym->ast_node : NULL;
    if (definition && definition->kind == AST_FUNC_DECL && definition->data.func_decl.declared_type)
        return codegen_type(cg, definition->data.func_decl.declared_type);
    mcc_type_t *type = mcc_type_through_typedefs(sym->type);
    if (call && type && type->kind == TYPE_FUNCTION && type->data.function.is_oldstyle)
        return call;
    return codegen_type(cg, sym->type);
}

anvil_func_t *codegen_get_or_declare_func(mcc_codegen_t *cg, mcc_symbol_t *sym, anvil_type_t *call, anvil_type_t **declared)
{
    sym = mcc_symbol_entity(sym);
    size_t index;
    if (codegen_find_func(cg, sym, &index)) {
        anvil_func_t *func = cg->funcs[index].func;
        anvil_type_t *type = cg->funcs[index].type;
        if (cg->funcs[index].sym != sym)
            codegen_add_func(cg, sym, func, type);
        if (declared)
            *declared = type;
        return func;
    }

    anvil_type_t *func_type = codegen_declaration_type(cg, sym, call);
    if (!func_type)
        return NULL;

    /* Declare the function with its final linkage: a static function used
     * before its definition must not be declared external first. */
    anvil_func_t *func = anvil_func_declare_linkage(cg->anvil_mod,
                                                    codegen_link_name(sym, sym->name),
                                                    func_type, codegen_symbol_linkage(sym));
    if (!func)
        return NULL;
    codegen_mark_function(cg, func, sym);
    int routine = codegen_library_routine(cg, sym);
    if (routine >= 0)
    {
        unsigned effects = library_routines[routine].effects;
        if (library_routines[routine].sets_errno && !cg->mcc_ctx->options.no_math_errno)
            effects |= ANVIL_EFFECT_WRITE_MEMORY;
        anvil_func_set_effects(func, effects);
        anvil_func_set_argument_memory_only(func, library_routines[routine].arguments_only);
    }
    codegen_add_func(cg, sym, func, func_type);
    if (declared)
        *declared = func_type;
    return func;
}

/* ============================================================
 * Public API - Code Generation
 * ============================================================ */

void codegen_debug_loc(mcc_codegen_t *cg, mcc_location_t loc)
{
    if (!loc.filename)
        return;
    unsigned file = codegen_debug_file(cg, loc);
    anvil_set_debug_loc(cg->anvil_ctx, file, loc.line > 0 ? (unsigned)loc.line : 0, loc.column > 0 ? (unsigned)loc.column : 0);
}

static void declare_definition(mcc_codegen_t *cg, mcc_ast_node_t *decl)
{
    if (!decl)
        return;
    if (decl->kind == AST_FUNC_DECL && decl->data.func_decl.is_definition && decl->data.func_decl.symbol)
        codegen_get_or_declare_func(cg, decl->data.func_decl.symbol, NULL, NULL);
    else if (decl->kind == AST_VAR_DECL)
        codegen_declare_initialized_global(cg, decl);
    else if (decl->kind == AST_DECL_LIST)
        for (size_t i = 0; i < decl->data.decl_list.num_decls; i++)
            declare_definition(cg, decl->data.decl_list.decls[i]);
}

bool mcc_codegen_declare_definitions(mcc_codegen_t *cg, mcc_ast_node_t *ast)
{
    if (!ast || ast->kind != AST_TRANSLATION_UNIT)
        return false;
    if (!cg->anvil_mod && !codegen_create_module(cg)) {
        mcc_error(cg->mcc_ctx, "cannot create the ANVIL module: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
    }
    for (size_t i = 0; i < ast->data.translation_unit.num_decls; i++)
        declare_definition(cg, ast->data.translation_unit.decls[i]);
    return !mcc_has_errors(cg->mcc_ctx);
}

bool mcc_codegen_generate(mcc_codegen_t *cg, mcc_ast_node_t *ast)
{
    if (!ast || ast->kind != AST_TRANSLATION_UNIT) {
        return false;
    }

    if (!mcc_codegen_declare_definitions(cg, ast))
        return false;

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
    if (!cg->anvil_mod && !codegen_create_module(cg)) {
        mcc_error(cg->mcc_ctx, "cannot create the ANVIL module: %s", anvil_ctx_get_error(cg->anvil_ctx));
        return false;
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
    codegen_debug_finish(cg);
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
