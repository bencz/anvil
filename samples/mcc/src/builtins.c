/*
 * MCC - Micro C Compiler
 * GCC's builtins (builtins.h).
 */
#include "mcc.h"
#include "builtins.h"

#include <string.h>

static const mcc_builtin_t builtins[] = {
    {"__builtin_popcount", MCC_BUILTIN_POPCOUNT, MCC_BUILTIN_UINT},
    {"__builtin_popcountl", MCC_BUILTIN_POPCOUNT, MCC_BUILTIN_ULONG},
    {"__builtin_popcountll", MCC_BUILTIN_POPCOUNT, MCC_BUILTIN_ULLONG},
    {"__builtin_clz", MCC_BUILTIN_CLZ, MCC_BUILTIN_UINT},
    {"__builtin_clzl", MCC_BUILTIN_CLZ, MCC_BUILTIN_ULONG},
    {"__builtin_clzll", MCC_BUILTIN_CLZ, MCC_BUILTIN_ULLONG},
    {"__builtin_ctz", MCC_BUILTIN_CTZ, MCC_BUILTIN_UINT},
    {"__builtin_ctzl", MCC_BUILTIN_CTZ, MCC_BUILTIN_ULONG},
    {"__builtin_ctzll", MCC_BUILTIN_CTZ, MCC_BUILTIN_ULLONG},
    {"__builtin_bswap16", MCC_BUILTIN_BSWAP, MCC_BUILTIN_U16},
    {"__builtin_bswap32", MCC_BUILTIN_BSWAP, MCC_BUILTIN_U32},
    {"__builtin_bswap64", MCC_BUILTIN_BSWAP, MCC_BUILTIN_U64},
    {"__builtin_expect", MCC_BUILTIN_EXPECT, MCC_BUILTIN_LONG},
};

const mcc_builtin_t *mcc_builtin_find(const char *name)
{
    for (size_t i = 0; name && i < sizeof(builtins) / sizeof(builtins[0]); i++)
        if (strcmp(builtins[i].name, name) == 0)
            return &builtins[i];
    return NULL;
}

mcc_type_t *mcc_builtin_operand_type(mcc_type_context_t *types, const mcc_builtin_t *builtin)
{
    switch (builtin->operand) {
    case MCC_BUILTIN_LONG:
        return mcc_type_long(types);
    case MCC_BUILTIN_ULONG:
        return mcc_type_ulong(types);
    case MCC_BUILTIN_ULLONG:
    case MCC_BUILTIN_U64:
        return mcc_type_ullong(types);
    case MCC_BUILTIN_U16:
        return mcc_type_ushort(types);
    default:
        return mcc_type_uint(types);
    }
}

static mcc_func_param_t *builtin_parameter(mcc_context_t *ctx, mcc_type_t *type, mcc_func_param_t *next)
{
    mcc_func_param_t *param = mcc_alloc(ctx, sizeof(*param));
    if (param) {
        param->name = NULL;
        param->type = type;
        param->next = next;
    }
    return param;
}

size_t mcc_builtin_arity(const mcc_builtin_t *builtin)
{
    return builtin->kind == MCC_BUILTIN_EXPECT ? 2 : 1;
}

mcc_type_t *mcc_builtin_function_type(mcc_context_t *ctx, mcc_type_context_t *types, const mcc_builtin_t *builtin)
{
    mcc_type_t *operand = mcc_builtin_operand_type(types, builtin);
    mcc_func_param_t *params = NULL;
    for (size_t i = 0; i < mcc_builtin_arity(builtin); i++) {
        params = builtin_parameter(ctx, operand, params);
        if (!params)
            return NULL;
    }
    mcc_type_t *result = builtin->kind == MCC_BUILTIN_BSWAP || builtin->kind == MCC_BUILTIN_EXPECT ? operand : mcc_type_int(types);
    return mcc_type_function(types, result, params, (int)mcc_builtin_arity(builtin), false);
}

static const char *const memory_routines[MCC_MEMORY_NONE] = {"memcpy", "memmove", "memset", "memcmp"};

const char *mcc_memory_routine_name(mcc_memory_routine_t routine)
{
    return routine < MCC_MEMORY_NONE ? memory_routines[routine] : NULL;
}

mcc_memory_routine_t mcc_memory_routine_find(const char *name, bool builtin)
{
    static const char prefix[] = "__builtin_";
    if (builtin && name && strncmp(name, prefix, sizeof(prefix) - 1) == 0)
        name += sizeof(prefix) - 1;
    else if (builtin)
        return MCC_MEMORY_NONE;
    for (int routine = 0; name && routine < MCC_MEMORY_NONE; routine++)
        if (strcmp(memory_routines[routine], name) == 0)
            return (mcc_memory_routine_t)routine;
    return MCC_MEMORY_NONE;
}

mcc_type_t *mcc_memory_routine_function_type(mcc_context_t *ctx, mcc_type_context_t *types, mcc_memory_routine_t routine)
{
    if (routine >= MCC_MEMORY_NONE)
        return NULL;
    mcc_type_t *bytes = mcc_type_pointer(types, mcc_type_void(types));
    mcc_type_t *source = mcc_type_pointer(types, mcc_type_qualified(types, mcc_type_void(types), QUAL_CONST));
    bool compare = routine == MCC_MEMORY_COMPARE;
    mcc_func_param_t *size = builtin_parameter(ctx, mcc_type_size_t(types), NULL);
    mcc_func_param_t *second = size ? builtin_parameter(ctx, routine == MCC_MEMORY_FILL ? mcc_type_int(types) : source, size) : NULL;
    mcc_func_param_t *first = second ? builtin_parameter(ctx, compare ? source : bytes, second) : NULL;
    return first ? mcc_type_function(types, compare ? mcc_type_int(types) : bytes, first, 3, false) : NULL;
}
