/* CSE's expression table (cse.c): open addressing with linear probing,
 * keyed by what makes two pure instructions compute the same value. */
#ifndef ANVIL_OPT_CSE_TABLE_H
#define ANVIL_OPT_CSE_TABLE_H

#include "anvil/anvil_internal.h"

#include <stddef.h>
#include <stdint.h>

/* A call's callee and up to five arguments. */
enum { ANVIL_CSE_OPERANDS = 6 };

/* The slots of a new table; growing doubles them. */
enum { ANVIL_CSE_INITIAL_CAP = 32 };

/* What makes two pure instructions compute the same value: opcode, FCMP
 * predicate, lane cast (of WIDEN_LOW, WIDEN_HIGH, NARROW), GEP source type,
 * operands (a call's callee among them) and result type (casts of one value
 * differ by it). */
typedef struct {
    anvil_op_t op;
    anvil_fcmp_pred_t fcmp_pred;
    anvil_op_t lane_cast;
    const anvil_type_t *aux_type;
    anvil_value_t *operands[ANVIL_CSE_OPERANDS];
    size_t count;
    anvil_type_t *type;
} anvil_cse_key_t;

/* Cells with result NULL are empty slots. */
typedef struct {
    anvil_cse_key_t key;
    anvil_value_t *result;
} anvil_cse_entry_t;

typedef struct {
    anvil_ctx_t *ctx;
    anvil_cse_entry_t *entries;
    size_t size; /* non-empty slots */
    size_t cap;  /* a power of two */
} anvil_cse_table_t;

/* A table of ANVIL_CSE_INITIAL_CAP slots (none when that fails). */
void anvil_cse_table_init(anvil_cse_table_t *table, anvil_ctx_t *ctx);
void anvil_cse_table_free(anvil_cse_table_t *table);
/* The hash of a key as stored (commutative operands in normal order); its
 * home slot is the hash's low bits. */
uint64_t anvil_cse_key_hash(const anvil_cse_key_t *key);
/* The result recorded for an equal key, else NULL. */
anvil_value_t *anvil_cse_table_lookup(anvil_cse_table_t *table, anvil_cse_key_t key);
/* Records `result` for `key`, replacing an equal key's; adds nothing for a
 * NULL result or when the table cannot grow (the error is set then). */
void anvil_cse_table_add(anvil_cse_table_t *table, anvil_cse_key_t key, anvil_value_t *result);
/* Empties occupied slot `index`, keeping every other entry reachable. */
void anvil_cse_table_remove(anvil_cse_table_t *table, size_t index);

#endif
