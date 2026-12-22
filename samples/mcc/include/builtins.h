/*
 * MCC - Micro C Compiler
 * GCC's bit builtins: __builtin_popcount, __builtin_clz, __builtin_ctz with
 * their l and ll forms, and __builtin_bswap16/32/64.  Their names are
 * reserved (C11 7.1.3): MCC declares one on its first use and computes it
 * inline (an ANVIL bit operation).
 */
#ifndef MCC_BUILTINS_H
#define MCC_BUILTINS_H

#include "types.h"

typedef enum {
    MCC_BUILTIN_POPCOUNT,
    MCC_BUILTIN_CLZ,
    MCC_BUILTIN_CTZ,
    MCC_BUILTIN_BSWAP
} mcc_bit_builtin_kind_t;

/* The C type of the operand: unsigned int, long, long long, or an exact
 * width of 16, 32 or 64 bits (the byte swaps, which return it too). */
typedef enum {
    MCC_BUILTIN_UINT,
    MCC_BUILTIN_ULONG,
    MCC_BUILTIN_ULLONG,
    MCC_BUILTIN_U16,
    MCC_BUILTIN_U32,
    MCC_BUILTIN_U64
} mcc_bit_builtin_operand_t;

typedef struct {
    const char *name;
    mcc_bit_builtin_kind_t kind;
    mcc_bit_builtin_operand_t operand;
} mcc_bit_builtin_t;

/* The builtin called `name`, or NULL. */
const mcc_bit_builtin_t *mcc_bit_builtin_find(const char *name);
/* Its operand's C type, and its prototype: the counts return int, the
 * byte swaps their operand's type. */
mcc_type_t *mcc_bit_builtin_operand_type(mcc_type_context_t *types, const mcc_bit_builtin_t *builtin);
mcc_type_t *mcc_bit_builtin_function_type(mcc_context_t *ctx, mcc_type_context_t *types, const mcc_bit_builtin_t *builtin);

#endif
