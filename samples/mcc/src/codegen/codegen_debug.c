/*
 * MCC - Micro C Compiler
 * Debug information (-g): the C types, functions and variables described
 * through ANVIL's debug type API.
 */

#include "codegen_internal.h"

#include <string.h>

static bool debug_enabled(const mcc_codegen_t *cg)
{
    return cg->mcc_ctx->options.debug_info && cg->anvil_mod;
}

unsigned codegen_debug_file(mcc_codegen_t *cg, mcc_location_t loc)
{
    if (!debug_enabled(cg) || !loc.filename)
        return 0;
    if (loc.filename != cg->debug_name) {
        cg->debug_file = anvil_module_add_debug_file(cg->anvil_mod, loc.filename, cg->mcc_ctx->options.debug_directory);
        cg->debug_name = loc.filename;
        if (!cg->debug_file)
            mcc_error_at(cg->mcc_ctx, loc, "cannot add '%s' to the debug information: %s", loc.filename, anvil_ctx_get_error(cg->anvil_ctx));
    }
    return cg->debug_file;
}

void codegen_debug_module(mcc_codegen_t *cg)
{
    if (!debug_enabled(cg))
        return;
    anvil_debug_language_t language = ANVIL_DEBUG_LANG_C11;
    switch (cg->mcc_ctx->options.c_std) {
    case MCC_STD_DEFAULT:
    case MCC_STD_C89:
    case MCC_STD_C90:
    case MCC_STD_GNU89:
        language = ANVIL_DEBUG_LANG_C89;
        break;
    case MCC_STD_C99:
    case MCC_STD_GNU99:
        language = ANVIL_DEBUG_LANG_C99;
        break;
    default:
        break;
    }
    if (anvil_module_set_debug_language(cg->anvil_mod, language) != ANVIL_OK || anvil_module_set_debug_producer(cg->anvil_mod, "MCC") != ANVIL_OK)
        mcc_error(cg->mcc_ctx, "cannot set up the debug information: %s", anvil_ctx_get_error(cg->anvil_ctx));
}

/* A scalar's name and encoding; false for a type that is no scalar. */
static bool scalar_form(const mcc_type_t *type, const char **name, anvil_debug_encoding_t *encoding)
{
    bool is_unsigned = type->is_unsigned;
    *encoding = is_unsigned ? ANVIL_DEBUG_ENCODING_UNSIGNED : ANVIL_DEBUG_ENCODING_SIGNED;
    switch (type->kind) {
    case TYPE_CHAR:
        *name = type->is_plain_char ? "char" : is_unsigned ? "unsigned char" : "signed char";
        *encoding = is_unsigned ? ANVIL_DEBUG_ENCODING_UNSIGNED_CHAR : ANVIL_DEBUG_ENCODING_SIGNED_CHAR;
        return true;
    case TYPE_SHORT:
        *name = is_unsigned ? "unsigned short" : "short";
        return true;
    case TYPE_INT:
        *name = is_unsigned ? "unsigned int" : "int";
        return true;
    case TYPE_LONG:
        *name = is_unsigned ? "unsigned long" : "long";
        return true;
    case TYPE_LONG_LONG:
        *name = is_unsigned ? "unsigned long long" : "long long";
        return true;
    case TYPE_BOOL:
        *name = "_Bool";
        *encoding = ANVIL_DEBUG_ENCODING_BOOLEAN;
        return true;
    case TYPE_FLOAT:
    case TYPE_DOUBLE:
    case TYPE_LONG_DOUBLE:
        *name = type->kind == TYPE_FLOAT ? "float" : type->kind == TYPE_DOUBLE ? "double" : "long double";
        *encoding = ANVIL_DEBUG_ENCODING_FLOAT;
        return true;
    case TYPE_COMPLEX_FLOAT:
    case TYPE_COMPLEX_DOUBLE:
    case TYPE_COMPLEX_LDOUBLE:
        *name = type->kind == TYPE_COMPLEX_FLOAT ? "complex float" : type->kind == TYPE_COMPLEX_DOUBLE ? "complex double" : "complex long double";
        *encoding = ANVIL_DEBUG_ENCODING_COMPLEX_FLOAT;
        return true;
    default:
        return false;
    }
}

/* One debug type per scalar form, whatever type object names it. */
static anvil_debug_type_t *debug_scalar(mcc_codegen_t *cg, const mcc_type_t *type)
{
    const char *name;
    anvil_debug_encoding_t encoding;
    if (!scalar_form(type, &name, &encoding) || !type->size)
        return NULL;
    for (size_t i = 0; i < cg->num_debug_scalars; i++)
        if (strcmp(cg->debug_scalars[i].name, name) == 0)
            return cg->debug_scalars[i].type;
    anvil_debug_type_t *scalar = anvil_debug_type_base(cg->anvil_mod, name, type->size, encoding);
    if (!scalar || cg->num_debug_scalars == sizeof(cg->debug_scalars) / sizeof(cg->debug_scalars[0]))
        return scalar;
    cg->debug_scalars[cg->num_debug_scalars].name = name;
    cg->debug_scalars[cg->num_debug_scalars].type = scalar;
    cg->num_debug_scalars++;
    return scalar;
}

/* A record's size and members, once it is defined (the record converted
 * while only declared is completed here, at its definition's next use or
 * at the end of the translation unit). */
static void debug_complete_record(mcc_codegen_t *cg, mcc_type_t *type)
{
    anvil_debug_type_t *record = type->debug_cached;
    if (!record || type->debug_completed || !type->data.record.is_complete)
        return;
    type->debug_completed = true;
    if (anvil_debug_type_set_size(record, type->size) != ANVIL_OK)
        return;
    for (mcc_struct_field_t *field = type->data.record.fields; field; field = field->next) {
        /* The fields code generation lays out (MCC rejects bit-fields). */
        if (!field->name && !(field->type && mcc_type_is_record(field->type)))
            continue;
        anvil_debug_type_t *member = codegen_debug_type(cg, field->type);
        if (member)
            anvil_debug_type_add_member(record, field->name, member, field->offset, 0, 0);
    }
}

static anvil_debug_type_t *debug_record(mcc_codegen_t *cg, mcc_type_t *type)
{
    if (!type->debug_cached) {
        size_t size = type->data.record.is_complete ? type->size : 0;
        anvil_debug_type_t *record = anvil_debug_type_struct(cg->anvil_mod, type->data.record.tag, size, type->kind == TYPE_UNION);
        if (!record)
            return NULL;
        /* Before the members: a member may point back to the record. */
        type->debug_cached = record;
        if (cg->num_debug_records == cg->cap_debug_records) {
            size_t capacity = cg->cap_debug_records ? cg->cap_debug_records * 2 : 16;
            void *grown = mcc_realloc_array(cg->mcc_ctx, cg->debug_records, cg->cap_debug_records, capacity, sizeof(cg->debug_records[0]));
            if (grown) {
                cg->debug_records = grown;
                cg->cap_debug_records = capacity;
            }
        }
        if (cg->num_debug_records < cg->cap_debug_records)
            cg->debug_records[cg->num_debug_records++] = type;
    }
    debug_complete_record(cg, type);
    return type->debug_cached;
}

void codegen_debug_enum_definition(mcc_codegen_t *cg, mcc_type_t *type)
{
    if (!debug_enabled(cg) || !type || type->kind != TYPE_ENUM || !type->data.enumeration.tag)
        return;
    if (cg->num_debug_enums == cg->cap_debug_enums) {
        size_t capacity = cg->cap_debug_enums ? cg->cap_debug_enums * 2 : 16;
        void *grown = mcc_realloc_array(cg->mcc_ctx, cg->debug_enums, cg->cap_debug_enums, capacity, sizeof(cg->debug_enums[0]));
        if (!grown)
            return;
        cg->debug_enums = grown;
        cg->cap_debug_enums = capacity;
    }
    cg->debug_enums[cg->num_debug_enums++] = mcc_type_canonical(type);
}

/* A reference to an enumeration by its tag is a type of its own, without
 * the constants: the latest definition of the tag has them. */
static mcc_type_t *enum_definition(mcc_codegen_t *cg, mcc_type_t *type)
{
    const char *tag = type->data.enumeration.tag;
    if (type->data.enumeration.constants || !tag)
        return type;
    for (size_t i = cg->num_debug_enums; i > 0; i--)
        if (strcmp(cg->debug_enums[i - 1]->data.enumeration.tag, tag) == 0)
            return cg->debug_enums[i - 1];
    return type;
}

static anvil_debug_type_t *debug_enum(mcc_codegen_t *cg, mcc_type_t *type)
{
    type = enum_definition(cg, type);
    if (type->debug_cached)
        return type->debug_cached;
    anvil_debug_type_t *enumeration = anvil_debug_type_enum(cg->anvil_mod, type->data.enumeration.tag, type->size, !type->is_unsigned);
    if (!enumeration)
        return NULL;
    for (mcc_enum_const_t *constant = type->data.enumeration.constants; constant; constant = constant->next)
        anvil_debug_type_add_enumerator(enumeration, constant->name, constant->value);
    type->debug_cached = enumeration;
    return enumeration;
}

static anvil_debug_type_t *debug_function(mcc_codegen_t *cg, mcc_type_t *type)
{
    size_t count = 0;
    for (mcc_func_param_t *param = type->data.function.params; param; param = param->next)
        count++;
    anvil_debug_type_t **params = count ? mcc_alloc_array(cg->mcc_ctx, count, sizeof(*params)) : NULL;
    if (count && !params)
        return NULL;
    size_t index = 0;
    for (mcc_func_param_t *param = type->data.function.params; param; param = param->next) {
        params[index] = codegen_debug_type(cg, param->type);
        if (!params[index])
            return NULL;
        index++;
    }
    anvil_debug_type_t *result = type->data.function.return_type && type->data.function.return_type->kind != TYPE_VOID
                                     ? codegen_debug_type(cg, type->data.function.return_type)
                                     : NULL;
    return anvil_debug_type_function(cg->anvil_mod, result, params, count, type->data.function.is_variadic, !type->data.function.is_oldstyle);
}

static anvil_debug_type_t *debug_unqualified(mcc_codegen_t *cg, mcc_type_t *type)
{
    switch (type->kind) {
    case TYPE_POINTER: {
        mcc_type_t *pointee = type->data.pointer.pointee;
        return anvil_debug_type_pointer(cg->anvil_mod, pointee && pointee->kind != TYPE_VOID ? codegen_debug_type(cg, pointee) : NULL);
    }
    case TYPE_ARRAY: {
        anvil_debug_type_t *element = codegen_debug_type(cg, type->data.array.element);
        bool known = !type->data.array.is_vla && !type->data.array.is_flexible;
        return element ? anvil_debug_type_array(cg->anvil_mod, element, known ? type->data.array.length : 0) : NULL;
    }
    case TYPE_FUNCTION:
        return debug_function(cg, type);
    case TYPE_STRUCT:
    case TYPE_UNION:
        return debug_record(cg, type->canonical ? type->canonical : type);
    case TYPE_ENUM:
        return debug_enum(cg, type->canonical ? type->canonical : type);
    default:
        return debug_scalar(cg, type);
    }
}

anvil_debug_type_t *codegen_debug_type(mcc_codegen_t *cg, mcc_type_t *type)
{
    if (!debug_enabled(cg) || !type || type->kind == TYPE_VOID)
        return NULL;
    /* A record or enumeration keeps its own entry; a qualified copy of it
     * keeps the qualified one. */
    bool tagged = type->kind == TYPE_STRUCT || type->kind == TYPE_UNION || type->kind == TYPE_ENUM;
    bool shared = tagged && (!type->canonical || type->canonical == type);
    if (type->debug_cached && !shared)
        return type->debug_cached;
    anvil_debug_type_t *result = debug_unqualified(cg, type);
    if (shared)
        return result;
    if (result && (type->qualifiers & QUAL_CONST))
        result = anvil_debug_type_qualified(cg->anvil_mod, result, ANVIL_DEBUG_QUALIFIER_CONST);
    if (result && (type->qualifiers & QUAL_VOLATILE))
        result = anvil_debug_type_qualified(cg->anvil_mod, result, ANVIL_DEBUG_QUALIFIER_VOLATILE);
    type->debug_cached = result;
    return result;
}

void codegen_debug_function(mcc_codegen_t *cg, anvil_func_t *func, mcc_type_t *type)
{
    anvil_debug_type_t *debug = codegen_debug_type(cg, type);
    if (debug)
        anvil_func_set_debug_type(func, debug);
}

void codegen_debug_variable(mcc_codegen_t *cg, const char *name, mcc_type_t *type, anvil_value_t *storage, mcc_location_t loc, unsigned arg_no)
{
    anvil_debug_type_t *debug = name ? codegen_debug_type(cg, type) : NULL;
    if (!debug || !storage)
        return;
    unsigned file = codegen_debug_file(cg, loc);
    if (anvil_debug_declare_variable(storage, name, debug, file, loc.line > 0 ? (unsigned)loc.line : 0, arg_no) == ANVIL_ERR_NOMEM)
        mcc_error_at(cg->mcc_ctx, loc, "cannot describe '%s' for the debugger: %s", name, anvil_ctx_get_error(cg->anvil_ctx));
}

void codegen_debug_global(mcc_codegen_t *cg, const char *name, mcc_type_t *type, anvil_value_t *global, mcc_location_t loc)
{
    anvil_debug_type_t *debug = name ? codegen_debug_type(cg, type) : NULL;
    if (!debug || !global)
        return;
    unsigned file = codegen_debug_file(cg, loc);
    if (anvil_debug_declare_global(global, name, debug, file, loc.line > 0 ? (unsigned)loc.line : 0) == ANVIL_ERR_NOMEM)
        mcc_error_at(cg->mcc_ctx, loc, "cannot describe '%s' for the debugger: %s", name, anvil_ctx_get_error(cg->anvil_ctx));
}

void codegen_debug_finish(mcc_codegen_t *cg)
{
    /* Completing a record may convert more of them: the list grows. */
    for (size_t i = 0; debug_enabled(cg) && i < cg->num_debug_records; i++)
        debug_complete_record(cg, cg->debug_records[i]);
}
