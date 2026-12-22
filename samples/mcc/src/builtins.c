/*
 * MCC - Micro C Compiler
 * GCC's bit builtins (builtins.h).
 */
#include "mcc.h"
#include "builtins.h"

#include <string.h>

static const mcc_bit_builtin_t bit_builtins[] = {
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
};

const mcc_bit_builtin_t *mcc_bit_builtin_find(const char *name)
{
    for (size_t i = 0; name && i < sizeof(bit_builtins) / sizeof(bit_builtins[0]); i++)
        if (strcmp(bit_builtins[i].name, name) == 0)
            return &bit_builtins[i];
    return NULL;
}

mcc_type_t *mcc_bit_builtin_operand_type(mcc_type_context_t *types, const mcc_bit_builtin_t *builtin)
{
    switch (builtin->operand) {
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

mcc_type_t *mcc_bit_builtin_function_type(mcc_context_t *ctx, mcc_type_context_t *types, const mcc_bit_builtin_t *builtin)
{
    mcc_func_param_t *param = mcc_alloc(ctx, sizeof(*param));
    if (!param)
        return NULL;
    param->name = NULL;
    param->type = mcc_bit_builtin_operand_type(types, builtin);
    param->next = NULL;
    mcc_type_t *result = builtin->kind == MCC_BUILTIN_BSWAP ? param->type : mcc_type_int(types);
    return mcc_type_function(types, result, param, 1, false);
}
