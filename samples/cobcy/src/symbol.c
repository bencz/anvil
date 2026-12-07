/* The symbol table: one namespace for data items, files and paragraphs. */
#include "cobcy.h"

#include <stdlib.h>
#include <string.h>

static symbol **table;
static size_t table_capacity;
static size_t table_count;

static size_t hash_name(const char *name)
{
    size_t hash = 2166136261u;
    for (; *name; name++)
        hash = (hash ^ (unsigned char)*name) * 16777619u;
    return hash;
}

static symbol **slot_for(const char *name)
{
    size_t mask = table_capacity - 1;
    for (size_t i = hash_name(name) & mask;; i = (i + 1) & mask)
        if (!table[i] || strcmp(table[i]->name, name) == 0)
            return &table[i];
}

static void grow(void)
{
    symbol **old = table;
    size_t old_capacity = table_capacity;
    table_capacity = table_capacity ? table_capacity * 2 : 64;
    table = xcalloc(table_capacity, sizeof *table);
    for (size_t i = 0; i < old_capacity; i++)
        if (old[i])
            *slot_for(old[i]->name) = old[i];
    free(old);
}

symbol *symbol_find(const char *name)
{
    return table_capacity ? *slot_for(name) : NULL;
}

symbol *symbol_add(const char *name, symbol_kind kind)
{
    if ((table_count + 1) * 2 > table_capacity)
        grow();
    symbol **slot = slot_for(name);
    if (*slot) {
        cob_error("'%s' is already defined", name);
        return NULL;
    }
    symbol *sym = xcalloc(1, sizeof *sym);
    sym->name = xstrdup(name);
    sym->kind = kind;
    *slot = sym;
    table_count++;
    return sym;
}

symbol *lookup_data(const char *name)
{
    symbol *sym = symbol_find(name);
    if (!sym) {
        cob_error("'%s' is not defined", name);
        return NULL;
    }
    if (sym->kind != SYM_RECORD && sym->kind != SYM_VARIABLE) {
        cob_error("'%s' is not a data item", name);
        return NULL;
    }
    return sym;
}

symbol *lookup_variable(const char *name)
{
    symbol *sym = lookup_data(name);
    if (sym && sym->kind != SYM_VARIABLE) {
        cob_error("'%s' is a group item; an elementary item is needed here", name);
        return NULL;
    }
    return sym;
}

char *c_name(const char *prefix, const char *name)
{
    size_t prefix_length = strlen(prefix);
    char *text = xcalloc(prefix_length + strlen(name) + 1, 1);
    memcpy(text, prefix, prefix_length);
    for (size_t i = 0; name[i]; i++)
        text[prefix_length + i] = name[i] == '-' ? '_' : name[i];
    return text;
}

static void free_symbol(symbol *sym)
{
    free(sym->name);
    free(sym->children);
    free(sym->pic.text);
    if (sym->file) {
        free(sym->file->data_name);
        free(sym->file->index_name);
        free(sym->file->record_name);
        free(sym->file->key_name);
        free(sym->file);
    }
    free(sym);
}

void symbols_free(void)
{
    for (size_t i = 0; i < table_capacity; i++)
        if (table[i])
            free_symbol(table[i]);
    free(table);
    table = NULL;
    table_capacity = 0;
    table_count = 0;
}
