/*
 * MCC - Micro C Compiler
 * Symbol table implementation
 */

#include "mcc.h"
#include <limits.h>

#define SYMBOL_TABLE_SIZE 256
#define TAG_TABLE_SIZE 64
#define LABEL_TABLE_SIZE 32

static const char *sym_kind_names[] = {
    [SYM_VAR]        = "variable",
    [SYM_FUNC]       = "function",
    [SYM_PARAM]      = "parameter",
    [SYM_TYPEDEF]    = "typedef",
    [SYM_STRUCT]     = "struct",
    [SYM_UNION]      = "union",
    [SYM_ENUM]       = "enum",
    [SYM_ENUM_CONST] = "enum constant",
    [SYM_LABEL]      = "label",
};

static unsigned hash_string(const char *s)
{
    unsigned h = 0;
    while (*s) {
        h = h * 31 + (unsigned char)*s++;
    }
    return h;
}

mcc_symtab_t *mcc_symtab_create(mcc_context_t *ctx, mcc_type_context_t *types)
{
    if (!ctx || !types) return NULL;
    mcc_symtab_t *symtab = mcc_alloc(ctx, sizeof(mcc_symtab_t));
    if (!symtab) return NULL;
    symtab->ctx = ctx;
    symtab->types = types;
    
    /* Create global scope */
    mcc_scope_t *global = mcc_alloc(ctx, sizeof(mcc_scope_t));
    if (!global) return NULL;
    global->table_size = SYMBOL_TABLE_SIZE;
    global->symbols = mcc_alloc_array(ctx, SYMBOL_TABLE_SIZE,
                                      sizeof(*global->symbols));
    if (!global->symbols) return NULL;
    global->tag_table_size = TAG_TABLE_SIZE;
    global->tags = mcc_alloc_array(ctx, TAG_TABLE_SIZE,
                                   sizeof(*global->tags));
    if (!global->tags) return NULL;
    global->is_file_scope = true;
    global->depth = 0;
    
    symtab->global = global;
    symtab->current = global;
    
    return symtab;
}

void mcc_symtab_destroy(mcc_symtab_t *symtab)
{
    (void)symtab; /* Arena allocated */
}

void mcc_symtab_push_scope(mcc_symtab_t *symtab)
{
    if (!symtab || !symtab->current) return;
    mcc_scope_t *scope = mcc_alloc(symtab->ctx, sizeof(mcc_scope_t));
    if (!scope) return;
    scope->parent = symtab->current;
    scope->table_size = SYMBOL_TABLE_SIZE;
    scope->symbols = mcc_alloc_array(symtab->ctx, SYMBOL_TABLE_SIZE,
                                     sizeof(*scope->symbols));
    if (!scope->symbols) return;
    scope->tag_table_size = TAG_TABLE_SIZE;
    scope->tags = mcc_alloc_array(symtab->ctx, TAG_TABLE_SIZE,
                                  sizeof(*scope->tags));
    if (!scope->tags) return;
    scope->is_block_scope = true;
    scope->depth = symtab->current->depth + 1;
    scope->stack_offset = symtab->current->stack_offset;
    
    symtab->current = scope;
}

void mcc_symtab_push_function_scope(mcc_symtab_t *symtab)
{
    if (!symtab || !symtab->current) return;
    mcc_scope_t *scope = mcc_alloc(symtab->ctx, sizeof(mcc_scope_t));
    if (!scope) return;
    scope->parent = symtab->current;
    scope->table_size = SYMBOL_TABLE_SIZE;
    scope->symbols = mcc_alloc_array(symtab->ctx, SYMBOL_TABLE_SIZE,
                                     sizeof(*scope->symbols));
    if (!scope->symbols) return;
    scope->tag_table_size = TAG_TABLE_SIZE;
    scope->tags = mcc_alloc_array(symtab->ctx, TAG_TABLE_SIZE,
                                  sizeof(*scope->tags));
    if (!scope->tags) return;
    scope->label_table_size = LABEL_TABLE_SIZE;
    scope->labels = mcc_alloc_array(symtab->ctx, LABEL_TABLE_SIZE,
                                    sizeof(*scope->labels));
    if (!scope->labels) return;
    scope->is_function_scope = true;
    scope->depth = symtab->current->depth + 1;
    scope->stack_offset = 0;
    
    symtab->current = scope;
}

void mcc_symtab_pop_scope(mcc_symtab_t *symtab)
{
    if (symtab->current->parent) {
        symtab->current = symtab->current->parent;
    }
}

mcc_scope_t *mcc_symtab_current_scope(mcc_symtab_t *symtab)
{
    return symtab->current;
}

bool mcc_symtab_is_global_scope(mcc_symtab_t *symtab)
{
    return symtab->current == symtab->global;
}

static mcc_symbol_t *lookup_in_scope(mcc_scope_t *scope, const char *name)
{
    unsigned h = hash_string(name) % scope->table_size;
    for (mcc_symbol_t *sym = scope->symbols[h]; sym; sym = sym->next) {
        if (strcmp(sym->name, name) == 0) {
            return sym;
        }
    }
    return NULL;
}

mcc_symbol_t *mcc_symtab_linked_declaration(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind)
{
    mcc_symbol_t *file_scope = lookup_in_scope(symtab->global, name);
    mcc_symbol_t *prior = mcc_symtab_lookup(symtab, name);
    bool linked = prior && prior->kind == kind && (kind == SYM_FUNC || prior->entity || prior == file_scope);
    if (!linked)
        prior = file_scope;
    if (!prior || prior->kind != kind)
        prior = mcc_symtab_block_declaration(symtab, name, kind);
    return prior && prior->kind == kind ? prior : NULL;
}

bool mcc_symtab_record_block_linkage(mcc_symtab_t *symtab, mcc_symbol_t *sym)
{
    if (symtab->block_linked_count == symtab->block_linked_capacity) {
        size_t capacity = symtab->block_linked_capacity ? symtab->block_linked_capacity * 2 : 16;
        mcc_symbol_t **grown = mcc_realloc_array(symtab->ctx, symtab->block_linked, symtab->block_linked_capacity, capacity,
                                                 sizeof(*grown));
        if (!grown)
            return false;
        symtab->block_linked = grown;
        symtab->block_linked_capacity = capacity;
    }
    symtab->block_linked[symtab->block_linked_count++] = sym;
    return true;
}

mcc_symbol_t *mcc_symtab_block_declaration(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind)
{
    for (size_t i = 0; i < symtab->block_linked_count; i++) {
        mcc_symbol_t *sym = symtab->block_linked[i];
        if (sym->unit == symtab->unit && sym->kind == kind && strcmp(sym->name, name) == 0)
            return sym;
    }
    return NULL;
}

mcc_symbol_t *mcc_symbol_entity(const mcc_symbol_t *sym)
{
    return (mcc_symbol_t *)(sym && sym->entity ? sym->entity : sym);
}

bool mcc_symbol_links_internally(const mcc_symbol_t *sym)
{
    const mcc_symbol_t *entity = mcc_symbol_entity(sym);
    return entity && entity->storage == STORAGE_STATIC;
}

mcc_symbol_t *mcc_symtab_block_external(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind)
{
    for (size_t i = 0; i < symtab->block_linked_count; i++) {
        mcc_symbol_t *sym = symtab->block_linked[i];
        if (sym->unit == symtab->unit && sym->kind == kind && strcmp(sym->name, name) == 0 && !mcc_symbol_links_internally(sym))
            return sym;
    }
    return NULL;
}

mcc_symbol_t *mcc_symtab_kind_conflict(mcc_symtab_t *symtab, const char *name, mcc_sym_kind_t kind, bool external)
{
    mcc_sym_kind_t other = kind == SYM_FUNC ? SYM_VAR : SYM_FUNC;
    mcc_symbol_t *file_scope = lookup_in_scope(symtab->global, name);
    if (file_scope && file_scope->kind == other && (external || file_scope->unit == symtab->unit))
        return file_scope;
    for (size_t i = 0; i < symtab->block_linked_count; i++) {
        mcc_symbol_t *sym = symtab->block_linked[i];
        if (sym->kind == other && strcmp(sym->name, name) == 0 && (sym->unit == symtab->unit || (external && !mcc_symbol_links_internally(sym))))
            return sym;
    }
    return NULL;
}

/* Reports a function declaration of `name` whose type is not compatible
 * with the earlier declaration `previous` of the same function (C11
 * 6.2.7p2); true when they agree. */
static bool function_types_agree(mcc_symtab_t *symtab, const char *name, mcc_type_t *type, const mcc_symbol_t *previous,
                                 mcc_location_t loc)
{
    if (!type || !previous->type || mcc_type_is_compatible(type, previous->type))
        return true;
    mcc_error_at(symtab->ctx, loc, "Conflicting types for '%s': '%s' vs previous '%s'", name, mcc_type_to_string(type),
                 mcc_type_to_string(previous->type));
    mcc_note(symtab->ctx, "Previous declaration at %s:%d", previous->location.filename, previous->location.line);
    return false;
}

/* Whether the composite type of a function declared without a prototype
 * (`unprototyped`) and with one (`prototype`) is the prototype (C11
 * 6.2.7p3). */
static bool prototype_completes(mcc_type_t *unprototyped, mcc_type_t *prototype)
{
    mcc_type_t *without = mcc_type_through_typedefs(unprototyped);
    mcc_type_t *with = mcc_type_through_typedefs(prototype);
    return without && with && without->kind == TYPE_FUNCTION && with->kind == TYPE_FUNCTION && without->data.function.is_oldstyle &&
           !with->data.function.is_oldstyle;
}

mcc_symbol_t *mcc_symtab_define(mcc_symtab_t *symtab, const char *name,
                                 mcc_sym_kind_t kind, mcc_type_t *type,
                                 mcc_location_t loc)
{
    if (!symtab || !symtab->current || !name) return NULL;
    /* Check for redefinition in current scope */
    mcc_symbol_t *existing = mcc_symtab_lookup_current(symtab, name);
    if (existing) {
        /* Allow function redeclaration only when the signatures are
         * compatible (C11 §6.7 allows redeclaration; §6.2.7 defines
         * compatibility). A mismatched redecl, e.g.
         *   int f(int);
         *   void f(char *);
         * is a hard error. */
        if (kind == SYM_FUNC && existing->kind == SYM_FUNC) {
            if (!function_types_agree(symtab, name, type, existing, loc))
                return NULL;
            /* Later calls are checked against the composite type.  A
             * definition keeps its own type. */
            if (prototype_completes(existing->type, type) && !existing->is_defined)
                existing->type = type;
            existing->unit = symtab->unit;
            return existing;
        }
        mcc_error_at(symtab->ctx, loc, "Redefinition of '%s'", name);
        mcc_note(symtab->ctx, "Previous definition at %s:%d",
                 existing->location.filename, existing->location.line);
        return NULL;
    }
    
    /* A block-scope function declaration names the function its linked
     * declaration declares, with a compatible type, and takes its prototype
     * when it has none (the composite type, C11 6.2.7p4). */
    mcc_symbol_t *entity = NULL;
    if (kind == SYM_FUNC && mcc_symtab_is_global_scope(symtab)) {
        mcc_symbol_t *earlier = mcc_symtab_block_declaration(symtab, name, SYM_FUNC);
        if (earlier && !function_types_agree(symtab, name, type, earlier, loc))
            return NULL;
    }
    if (kind == SYM_FUNC && !mcc_symtab_is_global_scope(symtab)) {
        mcc_symbol_t *prior = mcc_symtab_linked_declaration(symtab, name, SYM_FUNC);
        if (prior) {
            if (!function_types_agree(symtab, name, type, prior, loc))
                return NULL;
            entity = mcc_symbol_entity(prior);
            /* Only a visible declaration gives its type (C11 6.2.7p4):
             * one in another block, not visible here, must only agree. */
            if (prototype_completes(type, prior->type) && prior == mcc_symtab_lookup(symtab, name))
                type = prior->type;
        }
    }

    mcc_symbol_t *sym = mcc_alloc(symtab->ctx, sizeof(mcc_symbol_t));
    if (!sym) return NULL;
    sym->kind = kind;
    sym->name = mcc_strdup(symtab->ctx, name);
    if (!sym->name) return NULL;
    sym->type = type;
    sym->location = loc;
    sym->entity = entity;
    sym->unit = symtab->unit;
    if (kind == SYM_FUNC && !mcc_symtab_is_global_scope(symtab) && !mcc_symtab_record_block_linkage(symtab, sym))
        return NULL;
    
    /* Assign storage */
    if (kind == SYM_VAR || kind == SYM_PARAM) {
        if (mcc_symtab_is_global_scope(symtab)) {
            sym->data.global_name = sym->name;
            sym->link_name = sym->name;
        } else {
            /* Allocate stack slot */
            size_t size = type ? type->size : 4;
            size_t align = type ? type->align : 4;
            
            /* Align stack offset */
            size_t current_offset = symtab->current->stack_offset < 0
                ? SIZE_MAX : (size_t)symtab->current->stack_offset;
            if (align == 0 || (align & (align - 1)) != 0 ||
                current_offset > (size_t)INT_MAX ||
                align - 1 > (size_t)INT_MAX - current_offset) {
                mcc_error_at(symtab->ctx, loc,
                             "invalid or overflowing stack-slot alignment");
                return NULL;
            }
            current_offset = (current_offset + align - 1) & ~(align - 1);
            symtab->current->stack_offset = (int)current_offset;
            sym->data.stack_offset = symtab->current->stack_offset;
            if (size > (size_t)INT_MAX - current_offset) {
                mcc_error_at(symtab->ctx, loc,
                             "stack-frame size overflow for '%s'", name);
                return NULL;
            }
            symtab->current->stack_offset += (int)size;
        }
    } else if (kind == SYM_FUNC) {
        sym->data.global_name = sym->name;
        sym->link_name = sym->name;
    }
    
    /* Insert into hash table */
    unsigned h = hash_string(name) % symtab->current->table_size;
    sym->next = symtab->current->symbols[h];
    symtab->current->symbols[h] = sym;
    symtab->current->num_symbols++;
    
    return sym;
}

void mcc_symtab_close_unit(mcc_symtab_t *symtab, unsigned unit)
{
    mcc_scope_t *scope = symtab ? symtab->global : NULL;
    if (!scope) return;
    for (size_t bucket = 0; bucket < scope->table_size; bucket++) {
        mcc_symbol_t **link = &scope->symbols[bucket];
        while (*link) {
            mcc_symbol_t *sym = *link;
            if ((sym->kind == SYM_VAR || sym->kind == SYM_FUNC) &&
                sym->storage == STORAGE_STATIC) {
                char suffix[16];
                int length = snprintf(suffix, sizeof(suffix), ".%u", unit);
                size_t name_length = strlen(sym->name);
                char *unique = mcc_alloc(symtab->ctx,
                                         name_length + (size_t)length + 1);
                if (unique) {
                    memcpy(unique, sym->name, name_length);
                    memcpy(unique + name_length, suffix, (size_t)length + 1);
                    sym->link_name = unique;
                }
                /* The AST keeps the symbol; only name lookup forgets it. */
                *link = sym->next;
                scope->num_symbols--;
                continue;
            }
            link = &sym->next;
        }
    }
    while (symtab->hidden) {
        mcc_symbol_t *sym = symtab->hidden;
        symtab->hidden = sym->next;
        unsigned h = hash_string(sym->name) % scope->table_size;
        sym->next = scope->symbols[h];
        scope->symbols[h] = sym;
        scope->num_symbols++;
    }
    symtab->unit = unit + 1;
}

void mcc_symtab_hide_earlier_unit(mcc_symtab_t *symtab, const char *name)
{
    mcc_scope_t *scope = symtab ? symtab->global : NULL;
    if (!scope || !name)
        return;
    unsigned h = hash_string(name) % scope->table_size;
    for (mcc_symbol_t **link = &scope->symbols[h]; *link; link = &(*link)->next) {
        mcc_symbol_t *sym = *link;
        if (strcmp(sym->name, name) == 0) {
            if (sym->unit == symtab->unit)
                return;
            *link = sym->next;
            scope->num_symbols--;
            sym->next = symtab->hidden;
            symtab->hidden = sym;
            return;
        }
    }
}

mcc_symbol_t *mcc_symtab_lookup(mcc_symtab_t *symtab, const char *name)
{
    for (mcc_scope_t *scope = symtab->current; scope; scope = scope->parent) {
        mcc_symbol_t *sym = lookup_in_scope(scope, name);
        if (sym)
            return sym;
    }
    return NULL;
}

mcc_symbol_t *mcc_symtab_lookup_current(mcc_symtab_t *symtab, const char *name)
{
    return lookup_in_scope(symtab->current, name);
}

mcc_symbol_t *mcc_symtab_define_tag(mcc_symtab_t *symtab, const char *name,
                                     mcc_sym_kind_t kind, mcc_type_t *type,
                                     mcc_location_t loc)
{
    if (!symtab || !symtab->current || !name) return NULL;
    mcc_symbol_t *existing = mcc_symtab_lookup_tag_current(symtab, name);
    if (existing) {
        /* Allow incomplete type completion */
        if (!mcc_type_is_complete(existing->type) && type && mcc_type_is_complete(type)) {
            existing->type = type;
            existing->is_defined = true;
            return existing;
        }
        if (existing->is_defined) {
            mcc_error_at(symtab->ctx, loc, "Redefinition of tag '%s'", name);
            return NULL;
        }
        return existing;
    }
    
    mcc_symbol_t *sym = mcc_alloc(symtab->ctx, sizeof(mcc_symbol_t));
    if (!sym) return NULL;
    sym->kind = kind;
    sym->name = mcc_strdup(symtab->ctx, name);
    if (!sym->name) return NULL;
    sym->type = type;
    sym->location = loc;
    
    unsigned h = hash_string(name) % symtab->current->tag_table_size;
    sym->next = symtab->current->tags[h];
    symtab->current->tags[h] = sym;
    symtab->current->num_tags++;
    
    return sym;
}

mcc_symbol_t *mcc_symtab_lookup_tag(mcc_symtab_t *symtab, const char *name)
{
    for (mcc_scope_t *scope = symtab->current; scope; scope = scope->parent) {
        unsigned h = hash_string(name) % scope->tag_table_size;
        for (mcc_symbol_t *sym = scope->tags[h]; sym; sym = sym->next) {
            if (strcmp(sym->name, name) == 0) {
                return sym;
            }
        }
    }
    return NULL;
}

mcc_symbol_t *mcc_symtab_lookup_tag_current(mcc_symtab_t *symtab, const char *name)
{
    unsigned h = hash_string(name) % symtab->current->tag_table_size;
    for (mcc_symbol_t *sym = symtab->current->tags[h]; sym; sym = sym->next) {
        if (strcmp(sym->name, name) == 0) {
            return sym;
        }
    }
    return NULL;
}

mcc_symbol_t *mcc_symtab_define_label(mcc_symtab_t *symtab, const char *name,
                                       mcc_location_t loc)
{
    if (!symtab || !name) return NULL;
    /* Find function scope */
    mcc_scope_t *func_scope = symtab->current;
    while (func_scope && !func_scope->is_function_scope) {
        func_scope = func_scope->parent;
    }
    
    if (!func_scope) {
        mcc_error_at(symtab->ctx, loc, "Label '%s' outside of function", name);
        return NULL;
    }
    
    /* Check for redefinition */
    unsigned h = hash_string(name) % func_scope->label_table_size;
    for (mcc_symbol_t *sym = func_scope->labels[h]; sym; sym = sym->next) {
        if (strcmp(sym->name, name) == 0) {
            if (sym->is_defined) {
                mcc_error_at(symtab->ctx, loc, "Redefinition of label '%s'", name);
                return NULL;
            }
            sym->is_defined = true;
            sym->location = loc;
            return sym;
        }
    }
    
    mcc_symbol_t *sym = mcc_alloc(symtab->ctx, sizeof(mcc_symbol_t));
    if (!sym) return NULL;
    sym->kind = SYM_LABEL;
    sym->name = mcc_strdup(symtab->ctx, name);
    if (!sym->name) return NULL;
    sym->location = loc;
    sym->is_defined = true;
    
    sym->next = func_scope->labels[h];
    func_scope->labels[h] = sym;
    func_scope->num_labels++;
    
    return sym;
}

mcc_symbol_t *mcc_symtab_lookup_label(mcc_symtab_t *symtab, const char *name)
{
    if (!symtab || !name) return NULL;
    /* Find function scope */
    mcc_scope_t *func_scope = symtab->current;
    while (func_scope && !func_scope->is_function_scope) {
        func_scope = func_scope->parent;
    }
    
    if (!func_scope || !func_scope->labels) {
        return NULL;
    }
    
    unsigned h = hash_string(name) % func_scope->label_table_size;
    for (mcc_symbol_t *sym = func_scope->labels[h]; sym; sym = sym->next) {
        if (strcmp(sym->name, name) == 0) {
            return sym;
        }
    }
    
    /* Create forward reference */
    mcc_symbol_t *sym = mcc_alloc(symtab->ctx, sizeof(mcc_symbol_t));
    if (!sym) return NULL;
    sym->kind = SYM_LABEL;
    sym->name = mcc_strdup(symtab->ctx, name);
    if (!sym->name) return NULL;
    sym->is_defined = false;
    
    sym->next = func_scope->labels[h];
    func_scope->labels[h] = sym;
    func_scope->num_labels++;
    
    return sym;
}

bool mcc_symtab_is_typedef(mcc_symtab_t *symtab, const char *name)
{
    mcc_symbol_t *sym = mcc_symtab_lookup(symtab, name);
    return sym && sym->kind == SYM_TYPEDEF;
}

const char *mcc_sym_kind_name(mcc_sym_kind_t kind)
{
    if (kind < SYM_COUNT) {
        return sym_kind_names[kind];
    }
    return "unknown";
}
