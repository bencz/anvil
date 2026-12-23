/* Source-level debug information carried by the IR: the module's debug file
 * table, the builder's location and the locations of instructions and
 * functions (doc/IR.md, "Source locations"), and the debug types and
 * variables (doc/API.md, "Debug types and variables"). */
#include "anvil/anvil_internal.h"

#include <limits.h>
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
    for (anvil_debug_type_t *type = mod->debug_types, *next; type; type = next) {
        next = type->next;
        for (size_t i = 0; i < type->num_members; i++)
            free(type->members[i].name);
        free(type->members);
        free(type->name);
        free(type);
    }
    mod->debug_types = mod->last_debug_type = NULL;
    mod->num_debug_types = 0;
    for (anvil_debug_variable_t *variable = mod->debug_variables, *next; variable; variable = next) {
        next = variable->next;
        free(variable->name);
        free(variable);
    }
    mod->debug_variables = mod->last_debug_variable = NULL;
    for (anvil_func_t *func = mod->funcs; func; func = func->next) {
        func->debug_type = NULL;
        func->debug_variables = func->last_debug_variable = NULL;
    }
    free(mod->debug_producer);
    mod->debug_producer = NULL;
}

/* A bad argument: the context's error names the call refusing it. */
static void reject(const anvil_module_t *mod, const char *call)
{
    if (mod && mod->ctx)
        anvil_set_error(mod->ctx, ANVIL_ERR_INVALID_ARG, "%s: invalid argument", call);
}

static void *rejected_type(const anvil_module_t *mod, const char *call)
{
    reject(mod, call);
    return NULL;
}

static anvil_error_t rejected(const anvil_module_t *mod, const char *call)
{
    reject(mod, call);
    return ANVIL_ERR_INVALID_ARG;
}

anvil_error_t anvil_module_set_debug_language(anvil_module_t *mod, anvil_debug_language_t language)
{
    if (!mod || mod->destroyed || language < ANVIL_DEBUG_LANG_NONE || language >= ANVIL_DEBUG_LANG_COUNT)
        return rejected(mod, __func__);
    mod->debug_language = language;
    return ANVIL_OK;
}

anvil_error_t anvil_module_set_debug_producer(anvil_module_t *mod, const char *producer)
{
    if (!mod || mod->destroyed)
        return rejected(mod, __func__);
    char *copy = producer ? anvil_ctx_strdup(mod->ctx, producer) : NULL;
    if (producer && !copy)
        return ANVIL_ERR_NOMEM;
    free(mod->debug_producer);
    mod->debug_producer = copy;
    return ANVIL_OK;
}

static bool of_module(const anvil_debug_type_t *type, const anvil_module_t *mod)
{
    return type && type->module == mod;
}

static anvil_debug_type_t *new_type(anvil_module_t *mod, anvil_debug_type_kind_t kind, const char *name)
{
    if (!mod || mod->destroyed)
        return rejected_type(mod, __func__);
    anvil_debug_type_t *type = anvil_ctx_calloc(mod->ctx, 1, sizeof(*type));
    char *copy = name ? anvil_ctx_strdup(mod->ctx, name) : NULL;
    if (!type || (name && !copy)) {
        free(type);
        free(copy);
        return NULL;
    }
    type->kind = kind;
    type->module = mod;
    type->name = copy;
    type->index = mod->num_debug_types++;
    if (mod->last_debug_type)
        mod->last_debug_type->next = type;
    else
        mod->debug_types = type;
    mod->last_debug_type = type;
    return type;
}

/* The next member of `type`, its name copied; NULL when memory runs out. */
static anvil_debug_member_t *add_member(anvil_debug_type_t *type, const char *name)
{
    anvil_ctx_t *ctx = type->module->ctx;
    if (type->num_members == type->member_capacity) {
        size_t capacity = type->member_capacity ? type->member_capacity * 2 : 4;
        anvil_debug_member_t *grown = anvil_ctx_realloc(ctx, type->members, capacity * sizeof(*grown));
        if (!grown)
            return NULL;
        type->members = grown;
        type->member_capacity = capacity;
    }
    char *copy = name ? anvil_ctx_strdup(ctx, name) : NULL;
    if (name && !copy)
        return NULL;
    anvil_debug_member_t *member = &type->members[type->num_members++];
    *member = (anvil_debug_member_t){.name = copy};
    return member;
}

/* The digits a decimal's bytes hold with `sign`: two a byte but the sign's
 * half byte packed, one a byte in a numeric string but a separate sign's. */
static unsigned decimal_capacity(const anvil_debug_type_t *type, anvil_debug_decimal_sign_t sign)
{
    if (type->encoding == ANVIL_DEBUG_ENCODING_PACKED_DECIMAL)
        return (unsigned)(type->size * 2 - 1);
    bool separate = sign == ANVIL_DEBUG_SIGN_LEADING_SEPARATE || sign == ANVIL_DEBUG_SIGN_TRAILING_SEPARATE;
    return (unsigned)type->size - (separate ? 1u : 0u);
}

anvil_debug_type_t *anvil_debug_type_base(anvil_module_t *mod, const char *name, size_t size_bytes, anvil_debug_encoding_t encoding)
{
    if (!name || !size_bytes || encoding < ANVIL_DEBUG_ENCODING_SIGNED || encoding > ANVIL_DEBUG_ENCODING_NUMERIC_STRING ||
        (encoding == ANVIL_DEBUG_ENCODING_COMPLEX_FLOAT && size_bytes % 2) || size_bytes > UINT_MAX / 2)
        return rejected_type(mod, __func__);
    anvil_debug_type_t *type = new_type(mod, ANVIL_DEBUG_TYPE_BASE, name);
    if (type) {
        type->size = size_bytes;
        type->encoding = encoding;
        /* Until anvil_debug_type_set_decimal: every byte holds digits, a
         * packed decimal's last half byte its sign, and no digit follows
         * the point. */
        if (anvil_debug_encoding_is_decimal(encoding)) {
            type->sign = encoding == ANVIL_DEBUG_ENCODING_PACKED_DECIMAL ? ANVIL_DEBUG_SIGN_TRAILING_SEPARATE : ANVIL_DEBUG_SIGN_NONE;
            type->digits = decimal_capacity(type, type->sign);
        }
    }
    return type;
}

anvil_error_t anvil_debug_type_set_decimal(anvil_debug_type_t *type, unsigned digits, int scale, anvil_debug_decimal_sign_t sign)
{
    if (!type || type->kind != ANVIL_DEBUG_TYPE_BASE || !digits || !anvil_debug_encoding_is_decimal(type->encoding) || sign < ANVIL_DEBUG_SIGN_NONE ||
        sign >= ANVIL_DEBUG_SIGN_COUNT ||
        (type->encoding == ANVIL_DEBUG_ENCODING_PACKED_DECIMAL && sign != ANVIL_DEBUG_SIGN_NONE && sign != ANVIL_DEBUG_SIGN_TRAILING_SEPARATE) ||
        digits > decimal_capacity(type, sign))
        return rejected(type ? type->module : NULL, __func__);
    type->digits = digits;
    type->scale = scale;
    type->sign = sign;
    return ANVIL_OK;
}

anvil_debug_type_t *anvil_debug_type_pointer(anvil_module_t *mod, anvil_debug_type_t *pointee)
{
    if (pointee && !of_module(pointee, mod))
        return rejected_type(mod, __func__);
    anvil_debug_type_t *type = new_type(mod, ANVIL_DEBUG_TYPE_POINTER, NULL);
    if (type)
        type->target = pointee;
    return type;
}

anvil_debug_type_t *anvil_debug_type_struct(anvil_module_t *mod, const char *name, size_t size_bytes, bool is_union)
{
    anvil_debug_type_t *type = new_type(mod, is_union ? ANVIL_DEBUG_TYPE_UNION : ANVIL_DEBUG_TYPE_STRUCT, name);
    if (type)
        type->size = size_bytes;
    return type;
}

anvil_error_t anvil_debug_type_set_size(anvil_debug_type_t *aggregate, size_t size_bytes)
{
    if (!aggregate || (aggregate->kind != ANVIL_DEBUG_TYPE_STRUCT && aggregate->kind != ANVIL_DEBUG_TYPE_UNION))
        return rejected(aggregate ? aggregate->module : NULL, __func__);
    aggregate->size = size_bytes;
    return ANVIL_OK;
}

anvil_error_t anvil_debug_type_add_member(anvil_debug_type_t *aggregate, const char *name, anvil_debug_type_t *type, size_t offset_bytes, unsigned bit_size,
                                          unsigned bit_offset)
{
    if (!aggregate || (aggregate->kind != ANVIL_DEBUG_TYPE_STRUCT && aggregate->kind != ANVIL_DEBUG_TYPE_UNION) || !of_module(type, aggregate->module) ||
        (!bit_size && bit_offset))
        return rejected(aggregate ? aggregate->module : NULL, __func__);
    anvil_debug_member_t *member = add_member(aggregate, name);
    if (!member)
        return ANVIL_ERR_NOMEM;
    member->type = type;
    member->offset = offset_bytes;
    member->bit_size = bit_size;
    member->bit_offset = bit_offset;
    return ANVIL_OK;
}

anvil_debug_type_t *anvil_debug_type_array(anvil_module_t *mod, anvil_debug_type_t *element, size_t count)
{
    if (!of_module(element, mod))
        return rejected_type(mod, __func__);
    anvil_debug_type_t *type = new_type(mod, ANVIL_DEBUG_TYPE_ARRAY, NULL);
    if (type) {
        type->target = element;
        type->count = count;
    }
    return type;
}

anvil_debug_type_t *anvil_debug_type_function(anvil_module_t *mod, anvil_debug_type_t *result, anvil_debug_type_t *const *params, size_t num_params,
                                              bool variadic, bool prototyped)
{
    if ((result && !of_module(result, mod)) || (num_params && !params) || (variadic && !prototyped))
        return rejected_type(mod, __func__);
    for (size_t i = 0; i < num_params; i++)
        if (!of_module(params[i], mod))
            return rejected_type(mod, __func__);
    anvil_debug_member_t *members = num_params && mod ? anvil_ctx_calloc(mod->ctx, num_params, sizeof(*members)) : NULL;
    anvil_debug_type_t *type = !num_params || members ? new_type(mod, ANVIL_DEBUG_TYPE_FUNCTION, NULL) : NULL;
    if (!type) {
        free(members);
        return NULL;
    }
    type->target = result;
    type->variadic = variadic;
    type->prototyped = prototyped;
    type->members = members;
    type->member_capacity = type->num_members = num_params;
    for (size_t i = 0; i < num_params; i++)
        type->members[i].type = params[i];
    return type;
}

anvil_debug_type_t *anvil_debug_type_typedef(anvil_module_t *mod, const char *name, anvil_debug_type_t *type)
{
    if (!name || !of_module(type, mod))
        return rejected_type(mod, __func__);
    anvil_debug_type_t *alias = new_type(mod, ANVIL_DEBUG_TYPE_TYPEDEF, name);
    if (alias)
        alias->target = type;
    return alias;
}

anvil_debug_type_t *anvil_debug_type_qualified(anvil_module_t *mod, anvil_debug_type_t *type, anvil_debug_qualifier_t qualifier)
{
    if (!of_module(type, mod) || (qualifier != ANVIL_DEBUG_QUALIFIER_CONST && qualifier != ANVIL_DEBUG_QUALIFIER_VOLATILE))
        return rejected_type(mod, __func__);
    anvil_debug_type_t *qualified = new_type(mod, qualifier == ANVIL_DEBUG_QUALIFIER_CONST ? ANVIL_DEBUG_TYPE_CONST : ANVIL_DEBUG_TYPE_VOLATILE, NULL);
    if (qualified)
        qualified->target = type;
    return qualified;
}

anvil_debug_type_t *anvil_debug_type_enum(anvil_module_t *mod, const char *name, size_t size_bytes, bool is_signed)
{
    if (!size_bytes || size_bytes > sizeof(int64_t))
        return rejected_type(mod, __func__);
    anvil_debug_type_t *type = new_type(mod, ANVIL_DEBUG_TYPE_ENUM, name);
    if (type) {
        type->size = size_bytes;
        type->is_signed = is_signed;
    }
    return type;
}

anvil_error_t anvil_debug_type_add_enumerator(anvil_debug_type_t *enumeration, const char *name, int64_t value)
{
    if (!enumeration || enumeration->kind != ANVIL_DEBUG_TYPE_ENUM || !name)
        return rejected(enumeration ? enumeration->module : NULL, __func__);
    anvil_debug_member_t *member = add_member(enumeration, name);
    if (!member)
        return ANVIL_ERR_NOMEM;
    member->value = value;
    return ANVIL_OK;
}

anvil_error_t anvil_func_set_debug_type(anvil_func_t *func, anvil_debug_type_t *type)
{
    if (!func || !func->parent || !of_module(type, func->parent) || type->kind != ANVIL_DEBUG_TYPE_FUNCTION)
        return rejected(func ? func->parent : NULL, __func__);
    func->debug_type = type;
    return ANVIL_OK;
}

/* A new variable of `mod`, appended to its list; NULL when memory runs out. */
static anvil_debug_variable_t *new_variable(anvil_module_t *mod, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line)
{
    anvil_debug_variable_t *variable = anvil_ctx_calloc(mod->ctx, 1, sizeof(*variable));
    char *copy = anvil_ctx_strdup(mod->ctx, name);
    if (!variable || !copy) {
        free(variable);
        free(copy);
        return NULL;
    }
    variable->name = copy;
    variable->type = type;
    variable->file = file;
    variable->line = file ? line : 0;
    if (mod->last_debug_variable)
        mod->last_debug_variable->next = variable;
    else
        mod->debug_variables = variable;
    mod->last_debug_variable = variable;
    return variable;
}

static bool valid_declaration(const anvil_module_t *mod, const char *name, const anvil_debug_type_t *type, unsigned file)
{
    return mod && !mod->destroyed && name && name[0] && of_module(type, mod) && file <= mod->num_debug_files;
}

anvil_error_t anvil_debug_declare_variable(anvil_value_t *alloca, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line,
                                           unsigned arg_no)
{
    const anvil_instr_t *instr = alloca && alloca->kind == ANVIL_VAL_INSTR ? alloca->data.instr : NULL;
    anvil_func_t *func = instr && instr->op == ANVIL_OP_ALLOCA && instr->parent ? instr->parent->parent : NULL;
    if (!func || arg_no > func->num_params || !valid_declaration(func->parent, name, type, file))
        return rejected(func ? func->parent : NULL, __func__);
    anvil_debug_variable_t *variable = new_variable(func->parent, name, type, file, line);
    if (!variable)
        return ANVIL_ERR_NOMEM;
    variable->alloca = instr;
    variable->arg_no = arg_no;
    if (func->last_debug_variable)
        func->last_debug_variable->next_in_func = variable;
    else
        func->debug_variables = variable;
    func->last_debug_variable = variable;
    return ANVIL_OK;
}

anvil_error_t anvil_debug_declare_global(anvil_value_t *global, const char *name, anvil_debug_type_t *type, unsigned file, unsigned line)
{
    if (!global || global->kind != ANVIL_VAL_GLOBAL || !global->name || !valid_declaration(global->owner_module, name, type, file))
        return rejected(global && global->kind == ANVIL_VAL_GLOBAL ? global->owner_module : NULL, __func__);
    anvil_debug_variable_t *variable = new_variable(global->owner_module, name, type, file, line);
    if (!variable)
        return ANVIL_ERR_NOMEM;
    variable->global = global;
    return ANVIL_OK;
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
