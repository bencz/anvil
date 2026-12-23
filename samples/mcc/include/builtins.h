/*
 * MCC - Micro C Compiler
 * GCC's bit builtins: __builtin_popcount, __builtin_clz, __builtin_ctz with
 * their l and ll forms, and __builtin_bswap16/32/64; and its memory builtins
 * __builtin_memcpy, __builtin_memmove, __builtin_memset and __builtin_memcmp.
 * Their names are reserved (C11 7.1.3): MCC declares one on its first use
 * and computes it inline (an ANVIL bit operation), or as the block memory
 * operation of its routine whatever -fno-builtin says
 * (codegen_memory_routine, codegen_expr.c).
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

/* The C library's memory routines, which run as ANVIL's block memory
 * operations, and their __builtin_ forms. */
typedef enum {
    MCC_MEMORY_COPY,
    MCC_MEMORY_MOVE,
    MCC_MEMORY_FILL,
    MCC_MEMORY_COMPARE,
    MCC_MEMORY_NONE
} mcc_memory_routine_t;

/* The C library name of `routine` ("memcpy" for MCC_MEMORY_COPY). */
const char *mcc_memory_routine_name(mcc_memory_routine_t routine);
/* The routine called `name` ("memcpy"), or, when `builtin`, whose
 * __builtin_ form it is ("__builtin_memcpy"); MCC_MEMORY_NONE otherwise. */
mcc_memory_routine_t mcc_memory_routine_find(const char *name, bool builtin);
/* Its prototype, the builtin's: void *(void *, const void *, size_t) for
 * memcpy and memmove, void *(void *, int, size_t) for memset,
 * int (const void *, const void *, size_t) for memcmp. */
mcc_type_t *mcc_memory_routine_function_type(mcc_context_t *ctx, mcc_type_context_t *types, mcc_memory_routine_t routine);

#endif
