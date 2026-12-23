/* Source-level debug information carried by the IR: the module's debug file
 * table, the builder's location and the locations of instructions and
 * functions (doc/IR.md, "Source locations"). */
#include "anvil/anvil_internal.h"

#include <stdlib.h>
#include <string.h>

static bool same_directory(const char *a, const char *b)
{
    return a == b || (a && b && strcmp(a, b) == 0);
}

unsigned anvil_module_add_debug_file(anvil_module_t *mod, const char *name, const char *directory)
{
    if (!mod || mod->destroyed || !name || !name[0])
        return 0;
    if (directory && !directory[0])
        directory = NULL;
    for (size_t i = 0; i < mod->num_debug_files; i++)
        if (strcmp(mod->debug_files[i].name, name) == 0 && same_directory(mod->debug_files[i].directory, directory))
            return (unsigned)(i + 1);
    if (mod->num_debug_files >= UINT_MAX)
        return 0;
    if (mod->num_debug_files == mod->debug_file_capacity) {
        size_t capacity = mod->debug_file_capacity ? mod->debug_file_capacity * 2 : 4;
        anvil_debug_file_t *grown = anvil_ctx_realloc(mod->ctx, mod->debug_files, capacity * sizeof(*grown));
        if (!grown)
            return 0;
        mod->debug_files = grown;
        mod->debug_file_capacity = capacity;
    }
    char *name_copy = anvil_ctx_strdup(mod->ctx, name);
    char *directory_copy = directory ? anvil_ctx_strdup(mod->ctx, directory) : NULL;
    if (!name_copy || (directory && !directory_copy)) {
        free(name_copy);
        free(directory_copy);
        return 0;
    }
    mod->debug_files[mod->num_debug_files].name = name_copy;
    mod->debug_files[mod->num_debug_files].directory = directory_copy;
    return (unsigned)++mod->num_debug_files;
}

size_t anvil_module_debug_file_count(const anvil_module_t *mod)
{
    return mod ? mod->num_debug_files : 0;
}

bool anvil_module_debug_file(const anvil_module_t *mod, unsigned file, const char **name, const char **directory)
{
    if (!mod || file == 0 || file > mod->num_debug_files)
        return false;
    if (name)
        *name = mod->debug_files[file - 1].name;
    if (directory)
        *directory = mod->debug_files[file - 1].directory;
    return true;
}

void anvil_module_free_debug_info(anvil_module_t *mod)
{
    for (size_t i = 0; i < mod->num_debug_files; i++) {
        free(mod->debug_files[i].name);
        free(mod->debug_files[i].directory);
    }
    free(mod->debug_files);
    mod->debug_files = NULL;
    mod->num_debug_files = 0;
    mod->debug_file_capacity = 0;
}

static anvil_debug_loc_t make_loc(unsigned file, unsigned line, unsigned column)
{
    anvil_debug_loc_t loc = ANVIL_DEBUG_NO_LOC;
    if (file) {
        loc.file = file;
        loc.line = line;
        loc.column = column;
    }
    return loc;
}

bool anvil_debug_loc_valid(const anvil_module_t *mod, anvil_debug_loc_t loc)
{
    if (!loc.file)
        return loc.line == 0 && loc.column == 0;
    return mod && loc.file <= mod->num_debug_files;
}

void anvil_set_debug_loc(anvil_ctx_t *ctx, unsigned file, unsigned line, unsigned column)
{
    if (ctx)
        ctx->debug_loc = make_loc(file, line, column);
}

void anvil_clear_debug_loc(anvil_ctx_t *ctx)
{
    anvil_set_debug_loc(ctx, 0, 0, 0);
}

anvil_debug_loc_t anvil_get_debug_loc(const anvil_ctx_t *ctx)
{
    return ctx ? ctx->debug_loc : ANVIL_DEBUG_NO_LOC;
}

anvil_debug_loc_t anvil_debug_loc_suspend(anvil_ctx_t *ctx)
{
    anvil_debug_loc_t saved = ctx->debug_loc;
    ctx->debug_loc = ANVIL_DEBUG_NO_LOC;
    return saved;
}

void anvil_debug_loc_resume(anvil_ctx_t *ctx, anvil_debug_loc_t saved)
{
    ctx->debug_loc = saved;
}

anvil_debug_loc_t anvil_instr_get_debug_loc(const anvil_instr_t *instr)
{
    return instr ? instr->loc : ANVIL_DEBUG_NO_LOC;
}

anvil_debug_loc_t anvil_value_get_debug_loc(const anvil_value_t *value)
{
    if (!value || value->kind != ANVIL_VAL_INSTR)
        return ANVIL_DEBUG_NO_LOC;
    return anvil_instr_get_debug_loc(value->data.instr);
}

anvil_error_t anvil_func_set_debug_loc(anvil_func_t *func, unsigned file, unsigned line, unsigned column)
{
    if (!func)
        return ANVIL_ERR_INVALID_ARG;
    anvil_debug_loc_t loc = make_loc(file, line, column);
    if (!func->parent || !anvil_debug_loc_valid(func->parent, loc)) {
        anvil_set_error(func->owner_ctx, ANVIL_ERR_INVALID_ARG, "Debug file %u is not in the module of function %s", file, func->name ? func->name : "<anonymous>");
        return ANVIL_ERR_INVALID_ARG;
    }
    func->debug_loc = loc;
    return ANVIL_OK;
}

anvil_debug_loc_t anvil_func_get_debug_loc(const anvil_func_t *func)
{
    return func ? func->debug_loc : ANVIL_DEBUG_NO_LOC;
}
