/*
 * ANVIL - Common Subexpression Elimination (CSE) Pass
 * 
 * Identifies and eliminates redundant computations by reusing
 * previously computed values.
 * 
 * Example:
 *   a = x + y
 *   b = x + y  // Same computation
 * Becomes:
 *   a = x + y
 *   b = a      // Reuse previous result
 * 
 * anvil_pass_cse works within basic blocks; anvil_pass_gvn across blocks,
 * replacing an expression by an equal one in a dominating block.  A call
 * that writes nothing and is not observable (anvil_opt_call_repeatable) is
 * an expression too: within a block until something may write memory when
 * it reads memory, across blocks only when it reads none.
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "cse_table.h"
#include "anvil/anvil_analysis.h"
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

/* Pure operations (integer and pointer conversions included; FP
 * conversions depend on the floating-point environment), and calls that
 * return the same value again (anvil_opt_call_repeatable). */
static bool is_cse_candidate(const anvil_instr_t *instr)
{
    if (instr->op == ANVIL_OP_CALL)
        return !instr->call_arg_attrs && anvil_opt_call_repeatable(instr);
    return anvil_op_has(instr->op, ANVIL_OPF_PURE);
}

/* A candidate raising flags its function reads (an FP compare): an equal
 * one later raises nothing new unless something between may have cleared
 * them, which only an observable call does. */
static bool raises_read_flags(const anvil_instr_t *instr)
{
    return instr->op == ANVIL_OP_FCMP && anvil_opt_fp_environment_effect(instr);
}

/* A candidate whose value depends on memory as well. */
static bool reads_memory(const anvil_instr_t *instr)
{
    return instr->op == ANVIL_OP_CALL && (anvil_opt_call_effects(instr) & ANVIL_EFFECT_READ_MEMORY);
}

/* The key of a candidate; false when it has no result or another shape. */
static bool expr_key(const anvil_instr_t *instr, anvil_cse_key_t *key)
{
    bool walk = instr->op == ANVIL_OP_GEP || instr->op == ANVIL_OP_STRUCT_GEP;
    if (!instr->result || instr->num_operands > ANVIL_CSE_OPERANDS || !anvil_op_operand_count_valid(instr->op, instr->num_operands))
        return false;
    *key = (anvil_cse_key_t){
        .op = instr->op,
        .fcmp_pred = instr->fcmp_pred,
        .lane_cast = instr->lane_cast,
        .aux_type = walk ? instr->aux_type : NULL,
        .count = instr->num_operands,
        .type = instr->result->type,
    };
    for (size_t operand = 0; operand < instr->num_operands; operand++)
        key->operands[operand] = instr->operands[operand];
    return true;
}

/* An operand's identity for hashing and ordering, by value for constants. */
static uint64_t operand_identity(const anvil_value_t *value)
{
    if (anvil_opt_is_const_int(value))
        return anvil_hash_mix64((uint64_t)value->data.i) ^ (value->type ? (uint64_t)value->type->size << 56 : 0) ^ 1;
    return (uintptr_t)value;
}

/* A type's identity for hashing: types are compared structurally
 * (anvil_types_equal) and not uniqued, so never by address, which would
 * keep equal expressions apart depending on where their types live. */
static uint64_t type_identity(const anvil_type_t *type)
{
    return type ? (uint64_t)type->kind << 32 | (uint64_t)type->size : 0;
}

uint64_t anvil_cse_key_hash(const anvil_cse_key_t *key)
{
    uint64_t h = anvil_hash_mix64((uint64_t)key->op << 32 | (uint64_t)(unsigned)key->fcmp_pred);
    h = anvil_hash_mix64(h ^ (uint64_t)(unsigned)key->lane_cast);
    h = anvil_hash_mix64(h ^ type_identity(key->type));
    h = anvil_hash_mix64(h ^ type_identity(key->aux_type));
    for (size_t operand = 0; operand < key->count; operand++)
        h = anvil_hash_mix64(h ^ operand_identity(key->operands[operand]));
    return h;
}

static bool expr_equal(const anvil_cse_key_t *left, const anvil_cse_key_t *right)
{
    if (left->op != right->op || left->fcmp_pred != right->fcmp_pred || left->lane_cast != right->lane_cast || left->count != right->count ||
        !anvil_types_equal(left->type, right->type) ||
        (left->aux_type != right->aux_type && !anvil_types_equal(left->aux_type, right->aux_type)))
        return false;
    for (size_t operand = 0; operand < left->count; operand++) {
        if (!anvil_opt_same_operand(left->operands[operand], right->operands[operand]))
            return false;
    }
    return true;
}

bool anvil_opt_same_expression(const anvil_instr_t *left, const anvil_instr_t *right)
{
    anvil_cse_key_t first, second;
    return is_cse_candidate(left) && left->op != ANVIL_OP_CALL && expr_key(left, &first) && expr_key(right, &second) &&
           expr_equal(&first, &second);
}

void anvil_cse_table_init(anvil_cse_table_t *table, anvil_ctx_t *ctx)
{
    table->ctx = ctx;
    table->entries = anvil_ctx_calloc(ctx, ANVIL_CSE_INITIAL_CAP,
                                      sizeof(anvil_cse_entry_t));
    table->cap = table->entries ? ANVIL_CSE_INITIAL_CAP : 0;
    table->size = 0;
}

void anvil_cse_table_free(anvil_cse_table_t *table)
{
    free(table->entries);
    table->entries = NULL;
    table->size = 0;
    table->cap = 0;
}

/* Empties slot `index` and moves each later entry of its probe run whose
 * home slot is not cyclically in (hole, entry] back into the hole, so every
 * lookup still reaches every entry: an emptied slot would end the probe
 * chains through it, and which merges happen would follow where values
 * live in memory, which the hash takes. */
void anvil_cse_table_remove(anvil_cse_table_t *table, size_t index)
{
    size_t mask = table->cap - 1;
    size_t hole = index;
    for (size_t next = (hole + 1) & mask; table->entries[next].result; next = (next + 1) & mask) {
        size_t home = (size_t)anvil_cse_key_hash(&table->entries[next].key) & mask;
        if (((next - home) & mask) < ((next - hole) & mask))
            continue;
        table->entries[hole] = table->entries[next];
        hole = next;
    }
    table->entries[hole].result = NULL;
    table->size--;
}

/* Forgets the calls whose memory `instr` may change.  A removal may move a
 * later entry into the slot it emptied, so that slot is examined again. */
static void cse_table_forget(anvil_cse_table_t *table, const anvil_instr_t *instr)
{
    if (!table->size || !anvil_opt_may_change_memory(instr))
        return;
    for (size_t index = 0; table->size && index < table->cap;) {
        anvil_cse_entry_t *entry = &table->entries[index];
        if (entry->result && anvil_opt_changes_call_memory(instr, entry->result->data.instr))
            anvil_cse_table_remove(table, index);
        else
            index++;
    }
}

/* Normalise operand order for commutative ops so both orderings hash/match
 * the same slot. */
static inline void normalise_operands(anvil_cse_key_t *key)
{
    if (key->count == 2 && anvil_opt_commutative(key->op) && operand_identity(key->operands[0]) > operand_identity(key->operands[1])) {
        anvil_value_t *tmp = key->operands[0];
        key->operands[0] = key->operands[1];
        key->operands[1] = tmp;
    }
}

anvil_value_t *anvil_cse_table_lookup(anvil_cse_table_t *table, anvil_cse_key_t key)
{
    if (!table->entries || table->cap == 0) return NULL;

    normalise_operands(&key);
    size_t mask = table->cap - 1;
    size_t i = (size_t)anvil_cse_key_hash(&key) & mask;

    for (size_t probe = 0; probe < table->cap; probe++) {
        anvil_cse_entry_t *e = &table->entries[i];
        if (!e->result) return NULL;
        if (expr_equal(&e->key, &key))
            return e->result;
        i = (i + 1) & mask;
    }
    return NULL;
}

static void cse_table_resize(anvil_cse_table_t *table);

void anvil_cse_table_add(anvil_cse_table_t *table, anvil_cse_key_t key, anvil_value_t *result)
{
    if (!result) return;

    /* Grow at 70% load factor (allocate a table made empty). */
    if ((table->size + 1) * 10 > table->cap * 7) {
        cse_table_resize(table);
        /* A failed resize (an error set) adds nothing: removal and probes
         * need an empty slot. */
        if (!table->entries || (table->size + 1) * 10 > table->cap * 7)
            return;
    }

    normalise_operands(&key);
    size_t mask = table->cap - 1;
    size_t i = (size_t)anvil_cse_key_hash(&key) & mask;

    while (table->entries[i].result) {
        /* A global lookup may replace an expression from a sibling block. */
        if (expr_equal(&table->entries[i].key, &key)) {
            table->entries[i].result = result;
            return;
        }
        i = (i + 1) & mask;
    }
    table->entries[i].key = key;
    table->entries[i].result = result;
    table->size++;
}

static void cse_table_resize(anvil_cse_table_t *table)
{
    size_t old_cap = table->cap;
    anvil_cse_entry_t *old = table->entries;
    size_t new_cap = old_cap ? old_cap * 2 : ANVIL_CSE_INITIAL_CAP;

    if (old_cap > SIZE_MAX / 2 ||
        new_cap > SIZE_MAX / sizeof(anvil_cse_entry_t)) {
        anvil_set_error(table->ctx, ANVIL_ERR_NOMEM,
                        "CSE expression table capacity overflow");
        return;
    }
    table->entries = anvil_ctx_calloc(table->ctx, new_cap,
                                      sizeof(anvil_cse_entry_t));
    if (!table->entries) {
        table->entries = old;   /* best-effort: keep old on alloc failure */
        return;
    }
    table->cap = new_cap;
    table->size = 0;

    for (size_t i = 0; i < old_cap; i++) {
        if (old[i].result)
            anvil_cse_table_add(table, old[i].key, old[i].result);
    }
    free(old);
}

/* Process a single basic block for CSE.  `table` holds the expressions of
 * operands alone, `memory` the calls that read memory, each forgotten where
 * something may write memory it reads, `flags` the compares raising flags
 * the function reads, forgotten at an observable call. */
static bool cse_block(anvil_block_t *block, anvil_opt_uses_t *uses)
{
    bool changed = false;
    anvil_cse_table_t table;
    anvil_ctx_t *ctx = block && block->parent && block->parent->parent
        ? block->parent->parent->ctx : NULL;
    anvil_cse_table_init(&table, ctx);
    anvil_cse_table_t memory = {.ctx = ctx};
    anvil_cse_table_t flags = {.ctx = ctx};

    for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
        cse_table_forget(&memory, instr);
        if (flags.size && instr->op == ANVIL_OP_CALL && (anvil_opt_call_effects(instr) & ANVIL_EFFECT_OBSERVABLE)) {
            anvil_cse_table_free(&flags);
            flags = (anvil_cse_table_t){.ctx = ctx};
        }
        anvil_cse_key_t key;
        if (!is_cse_candidate(instr) || !expr_key(instr, &key))
            continue;

        anvil_cse_table_t *home = reads_memory(instr) ? &memory : raises_read_flags(instr) ? &flags : &table;
        anvil_value_t *existing = anvil_cse_table_lookup(home, key);

        if (existing && instr->result) {
            /* The earlier expression dominates this instruction, and a valid
             * SSA result may also be used by successor blocks or PHIs.  Replace
             * every use before deleting the duplicate; a block-local rewrite
             * can otherwise leave cross-block uses referring to a NOP. */
            /* The survivor stands for both: a no-wrap guarantee only
             * if both carried it. */
            existing->data.instr->no_wrap &= instr->no_wrap;
            int replaced = anvil_opt_uses_replace(uses, instr->result, existing);
            if (replaced > 0) {
                anvil_opt_erase_instr(instr);
                changed = true;
            }
        } else if (instr->result) {
            anvil_cse_table_add(home, key, instr->result);
        }
    }

    anvil_cse_table_free(&table);
    anvil_cse_table_free(&memory);
    anvil_cse_table_free(&flags);
    return changed;
}

/* Main CSE pass */
anvil_pass_result_t anvil_pass_cse(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks) return ANVIL_PASS_RUN_UNCHANGED;
    
    bool changed = false;
    anvil_opt_uses_t uses;
    anvil_opt_uses_build(&uses, func);

    /* Process each basic block independently (local CSE) */
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        if (cse_block(block, &uses)) {
            changed = true;
        }
    }
    anvil_opt_uses_destroy(&uses);
    
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* Dominance-based value numbering for integer expressions and calls that
 * read no memory. Memory and FP environment effects are deliberately
 * outside this expression domain. */
anvil_pass_result_t anvil_pass_gvn(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->blocks)
        return ANVIL_PASS_RUN_UNCHANGED;

    anvil_opt_cfg_t cfg;
    if (!anvil_opt_cfg_build(func, &cfg))
        return ANVIL_PASS_RUN_ERROR;

    anvil_cse_table_t table;
    anvil_cse_table_init(&table, ctx);
    anvil_opt_uses_t uses;
    anvil_opt_uses_build(&uses, func);
    bool changed = false;
    for (size_t rank = 0; table.entries && rank < cfg.reachable_count; rank++)
    {
        size_t block_index = cfg.rpo[rank];
        anvil_block_t *block = cfg.blocks[block_index];
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
        {
            anvil_cse_key_t key;
            if (!is_cse_candidate(instr) || instr->op == ANVIL_OP_FCMP || reads_memory(instr) || !expr_key(instr, &key))
                continue;

            anvil_value_t *existing = anvil_cse_table_lookup(&table, key);
            size_t defining_block = existing ? anvil_opt_cfg_index(&cfg, existing->data.instr->parent) : SIZE_MAX;
            if (existing && anvil_types_equal(existing->type, instr->result->type) && anvil_opt_cfg_dominates(&cfg, defining_block, block_index))
            {
                existing->data.instr->no_wrap &= instr->no_wrap;
                anvil_opt_uses_replace(&uses, instr->result, existing);
                anvil_opt_erase_instr(instr);
                changed = true;
            }
            else
            {
                anvil_cse_table_add(&table, key, instr->result);
                if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
                    break;
            }
        }

        if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
            break;
    }

    anvil_opt_uses_destroy(&uses);
    anvil_cse_table_free(&table);
    anvil_opt_cfg_destroy(&cfg);
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;

    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
