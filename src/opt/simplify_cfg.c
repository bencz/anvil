/*
 * ANVIL - Simplify CFG Pass
 * 
 * Simplifies the control flow graph:
 * - Removes unreachable blocks
 * - Merges blocks with single predecessor/successor
 * - Removes empty blocks (just a branch), except a loop's needed preheader
 *   and a loop exit's block of PHI copies
 * - Simplifies conditional branches with constant conditions
 * - Gives every loop entered from outside a preheader
 * - Moves the work both sides of a two-way branch begin or end with out of
 *   them (merge_sides)
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "anvil/anvil_analysis.h"
#include "opt_utils.h"
#include "loop_utils.h"
#include <stdlib.h>
#include <string.h>

typedef struct {
    anvil_ctx_t *ctx;
    anvil_block_t **blocks;
    size_t count;
    anvil_block_t **hash_keys;
    size_t *hash_values;
    size_t hash_cap;
} block_index_t;

static void block_index_destroy(block_index_t *index)
{
    if (!index) return;
    free(index->blocks);
    free(index->hash_keys);
    free(index->hash_values);
    memset(index, 0, sizeof(*index));
}

static bool block_index_build(anvil_func_t *func, block_index_t *index)
{
    memset(index, 0, sizeof(*index));
    index->ctx = func->parent->ctx;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        if (index->count == SIZE_MAX) {
            anvil_set_error(index->ctx, ANVIL_ERR_NOMEM,
                            "CFG block count overflow");
            return false;
        }
        index->count++;
    }
    if (index->count == 0) return true;
    index->blocks = anvil_ctx_malloc(
        index->ctx, index->count * sizeof(*index->blocks));
    if (!index->blocks) return false;

    if (index->count > SIZE_MAX / 2) {
        anvil_set_error(index->ctx, ANVIL_ERR_NOMEM,
                        "CFG block index capacity overflow");
        block_index_destroy(index);
        return false;
    }
    size_t required = index->count * 2;
    size_t cap = 1;
    while (cap < required) {
        if (cap > SIZE_MAX / 2) {
            anvil_set_error(index->ctx, ANVIL_ERR_NOMEM,
                            "CFG block index capacity overflow");
            block_index_destroy(index);
            return false;
        }
        cap *= 2;
    }
    index->hash_keys = anvil_ctx_calloc(
        index->ctx, cap, sizeof(*index->hash_keys));
    index->hash_values = anvil_ctx_malloc(
        index->ctx, cap * sizeof(*index->hash_values));
    if (!index->hash_keys || !index->hash_values) {
        block_index_destroy(index);
        return false;
    }
    index->hash_cap = cap;

    size_t i = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        index->blocks[i] = block;
        size_t slot = (size_t)anvil_hash_mix64((uintptr_t)block) & (cap - 1);
        while (index->hash_keys[slot]) slot = (slot + 1) & (cap - 1);
        index->hash_keys[slot] = block;
        index->hash_values[slot] = i++;
    }
    return true;
}

static bool block_index_find(const block_index_t *index,
                             anvil_block_t *block, size_t *result)
{
    if (!index || !block || index->hash_cap == 0) return false;
    size_t slot = (size_t)anvil_hash_mix64((uintptr_t)block) & (index->hash_cap - 1);
    for (size_t probe = 0; probe < index->hash_cap; probe++) {
        if (!index->hash_keys[slot]) return false;
        if (index->hash_keys[slot] == block) {
            *result = index->hash_values[slot];
            return true;
        }
        slot = (slot + 1) & (index->hash_cap - 1);
    }
    return false;
}

static bool mark_reachable_iterative(const block_index_t *index,
                                     anvil_block_t *entry,
                                     bool *reachable,
                                     anvil_block_t **worklist)
{
    if (!entry) return true;
    size_t entry_index;
    if (!block_index_find(index, entry, &entry_index)) {
        anvil_set_error(index->ctx, ANVIL_ERR_INVALID_ARG,
                        "Function entry is not in its block list");
        return false;
    }

    size_t head = 0;
    size_t tail = 0;
    reachable[entry_index] = true;
    worklist[tail++] = entry;

#define PUSH_REACHABLE(target_) do {                                      \
        anvil_block_t *target_value_ = (target_);                         \
        size_t target_index_;                                             \
        if (target_value_ &&                                              \
            block_index_find(index, target_value_, &target_index_) &&     \
            !reachable[target_index_]) {                                  \
            reachable[target_index_] = true;                              \
            worklist[tail++] = target_value_;                             \
        }                                                                 \
    } while (0)
    while (head < tail) {
        anvil_instr_t *term = worklist[head++]->last;
        if (!term) continue;
        if (term->op == ANVIL_OP_BR) {
            PUSH_REACHABLE(term->true_block);
        } else if (term->op == ANVIL_OP_BR_COND) {
            PUSH_REACHABLE(term->true_block);
            PUSH_REACHABLE(term->false_block);
        } else if (term->op == ANVIL_OP_SWITCH) {
            PUSH_REACHABLE(term->true_block);
            for (size_t i = 0; i < term->num_switch_cases; i++) {
                if (term->switch_blocks)
                    PUSH_REACHABLE(term->switch_blocks[i]);
            }
        }
    }
#undef PUSH_REACHABLE
    return true;
}

static bool switch_target_seen(const anvil_instr_t *term, size_t before,
                               anvil_block_t *target)
{
    if (!target) return true;
    if (term->true_block == target) return true;
    for (size_t i = 0; i < before; i++) {
        if (term->switch_blocks && term->switch_blocks[i] == target)
            return true;
    }
    return false;
}

static bool add_pred_count(const block_index_t *index, size_t *counts,
                           anvil_block_t *target)
{
    size_t target_index;
    if (!target || !block_index_find(index, target, &target_index)) return true;
    if (counts[target_index] == SIZE_MAX) {
        anvil_set_error(index->ctx, ANVIL_ERR_NOMEM,
                        "CFG predecessor count overflow");
        return false;
    }
    counts[target_index]++;
    return true;
}

/* Walk the function once and populate block->preds for every block. We
 * refresh this cache at the top of each do-while iteration; count_preds
 * below then runs in O(1) instead of O(n) per call. */
static bool recompute_preds(anvil_func_t *func, const block_index_t *index)
{
    anvil_ctx_t *ctx = func->parent->ctx;
    size_t *counts = anvil_ctx_calloc(ctx, index->count, sizeof(*counts));
    anvil_block_t ***new_preds = anvil_ctx_calloc(
        ctx, index->count, sizeof(*new_preds));
    size_t *written = anvil_ctx_calloc(ctx, index->count, sizeof(*written));
    if (!counts || !new_preds || !written) goto fail;

    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *term = block->last;
        if (!term) continue;
        if (term->op == ANVIL_OP_BR && term->true_block) {
            if (!add_pred_count(index, counts, term->true_block)) goto fail;
        } else if (term->op == ANVIL_OP_BR_COND) {
            if (!add_pred_count(index, counts, term->true_block)) goto fail;
            if (term->false_block != term->true_block &&
                !add_pred_count(index, counts, term->false_block)) goto fail;
        } else if (term->op == ANVIL_OP_SWITCH) {
            if (!add_pred_count(index, counts, term->true_block)) goto fail;
            for (size_t i = 0; i < term->num_switch_cases; i++) {
                anvil_block_t *target = term->switch_blocks
                    ? term->switch_blocks[i] : NULL;
                if (!switch_target_seen(term, i, target) &&
                    !add_pred_count(index, counts, target)) goto fail;
            }
        }
    }

    for (size_t i = 0; i < index->count; i++) {
        if (counts[i]) {
            new_preds[i] = anvil_ctx_malloc(
                ctx, counts[i] * sizeof(*new_preds[i]));
            if (!new_preds[i]) goto fail;
        }
    }

#define ADD_PRED(target_, pred_) do {                                      \
        size_t target_index_;                                              \
        if ((target_) && block_index_find(index, (target_), &target_index_)) \
            new_preds[target_index_][written[target_index_]++] = (pred_);  \
    } while (0)
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *term = block->last;
        if (!term) continue;
        if (term->op == ANVIL_OP_BR) {
            ADD_PRED(term->true_block, block);
        } else if (term->op == ANVIL_OP_BR_COND) {
            ADD_PRED(term->true_block, block);
            if (term->false_block != term->true_block)
                ADD_PRED(term->false_block, block);
        } else if (term->op == ANVIL_OP_SWITCH) {
            ADD_PRED(term->true_block, block);
            for (size_t i = 0; i < term->num_switch_cases; i++) {
                anvil_block_t *target = term->switch_blocks
                    ? term->switch_blocks[i] : NULL;
                if (!switch_target_seen(term, i, target))
                    ADD_PRED(target, block);
            }
        }
    }
#undef ADD_PRED

    for (size_t i = 0; i < index->count; i++) {
        free(index->blocks[i]->preds);
        index->blocks[i]->preds = new_preds[i];
        index->blocks[i]->num_preds = counts[i];
        new_preds[i] = NULL;
    }
    free(counts);
    free(new_preds);
    free(written);
    return true;

fail:
    if (new_preds) {
        for (size_t i = 0; i < index->count; i++) free(new_preds[i]);
    }
    free(counts);
    free(new_preds);
    free(written);
    return false;
}

/* Count predecessors of a block (O(1) after recompute_preds). */
static size_t count_preds(anvil_func_t *func, anvil_block_t *target)
{
    (void)func;
    return target ? target->num_preds : 0;
}

/* Check if block has only one instruction (the terminator) */
static bool is_empty_block(anvil_block_t *block)
{
    return block->first == block->last && 
           block->first && 
           block->first->op == ANVIL_OP_BR;
}

static void replace_branch_target(anvil_func_t *func, 
                                   anvil_block_t *old_block, 
                                   anvil_block_t *new_block)
{
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        anvil_opt_redirect_edge(block->last, old_block, new_block);
}

static bool copy_block_preds(anvil_block_t *block,
                             anvil_block_t ***out_preds,
                             size_t *out_count)
{
    *out_preds = NULL;
    *out_count = block ? block->num_preds : 0;
    if (!block || block->num_preds == 0) return true;

    anvil_ctx_t *ctx = block->parent && block->parent->parent
        ? block->parent->parent->ctx : NULL;
    anvil_block_t **preds = anvil_ctx_malloc(
        ctx, block->num_preds * sizeof(*preds));
    if (!preds) return false;

    memcpy(preds, block->preds, block->num_preds * sizeof(*preds));
    *out_preds = preds;
    return true;
}

typedef struct {
    anvil_instr_t *instr;
    anvil_value_t **operands;
    anvil_block_t **blocks;
    size_t count;
} phi_rewrite_plan_t;

static bool rewrite_phi_predecessor(anvil_block_t *block,
                                    anvil_block_t *old_pred,
                                    anvil_block_t **new_preds,
                                    size_t num_new_preds)
{
    if (!block) return true;

    /* Removing or renaming an incoming edge does not allocate and is therefore
     * atomic.  The expanding case below preflights every PHI before committing
     * any of them, so OOM cannot leave a partially rewritten CFG. */
    if (num_new_preds <= 1) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            if (instr->op != ANVIL_OP_PHI) break;
            while (num_new_preds == 0 && anvil_opt_phi_remove_incoming(instr, old_pred))
                continue;
            for (size_t i = 0; i < instr->num_phi_incoming; i++) {
                if (instr->phi_blocks[i] == old_pred)
                    instr->phi_blocks[i] = new_preds[0];
            }
        }
        return true;
    }

    anvil_ctx_t *ctx = block->parent && block->parent->parent
        ? block->parent->parent->ctx : NULL;
    if (!ctx) return false;

    for (size_t p = 0; p < num_new_preds; p++) {
        if (!new_preds[p]) {
            anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                            "Cannot add a null PHI predecessor");
            return false;
        }
        for (size_t q = 0; q < p; q++) {
            if (new_preds[p] == new_preds[q]) {
                anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                "Cannot add duplicate PHI predecessors");
                return false;
            }
        }
    }

    size_t num_plans = 0;
    for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
        if (instr->op != ANVIL_OP_PHI) break;
        for (size_t i = 0; i < instr->num_phi_incoming; i++) {
            if (instr->phi_blocks[i] == old_pred) {
                num_plans++;
                break;
            }
        }
    }
    if (num_plans == 0) return true;

    phi_rewrite_plan_t *plans = anvil_ctx_calloc(
        ctx, num_plans, sizeof(*plans));
    if (!plans) return false;

    size_t plan_index = 0;
    for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
        if (instr->op != ANVIL_OP_PHI) break;
        size_t old_index = SIZE_MAX;
        for (size_t i = 0; i < instr->num_phi_incoming; i++) {
            if (instr->phi_blocks[i] == old_pred) {
                if (old_index != SIZE_MAX) {
                    anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                    "PHI contains duplicate predecessor");
                    goto fail;
                }
                old_index = i;
            } else {
                for (size_t p = 0; p < num_new_preds; p++) {
                    if (instr->phi_blocks[i] == new_preds[p]) {
                        anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                        "PHI predecessor rewrite would collide");
                        goto fail;
                    }
                }
            }
        }
        if (old_index == SIZE_MAX) continue;

        if (instr->num_phi_incoming > SIZE_MAX - (num_new_preds - 1)) {
            anvil_set_error(ctx, ANVIL_ERR_NOMEM,
                            "PHI incoming count overflow");
            goto fail;
        }
        size_t new_count = instr->num_phi_incoming + num_new_preds - 1;
        phi_rewrite_plan_t *plan = &plans[plan_index++];
        plan->instr = instr;
        plan->count = new_count;
        plan->operands = anvil_ctx_malloc(
            ctx, new_count * sizeof(*plan->operands));
        plan->blocks = anvil_ctx_malloc(
            ctx, new_count * sizeof(*plan->blocks));
        if (!plan->operands || !plan->blocks) goto fail;

        size_t out = 0;
        for (size_t i = 0; i < instr->num_phi_incoming; i++) {
            if (i != old_index) {
                plan->operands[out] = instr->operands[i];
                plan->blocks[out++] = instr->phi_blocks[i];
                continue;
            }
            for (size_t p = 0; p < num_new_preds; p++) {
                plan->operands[out] = instr->operands[i];
                plan->blocks[out++] = new_preds[p];
            }
        }
    }

    for (size_t i = 0; i < num_plans; i++) {
        anvil_instr_t *instr = plans[i].instr;
        free(instr->operands);
        free(instr->phi_blocks);
        instr->operands = plans[i].operands;
        instr->phi_blocks = plans[i].blocks;
        instr->num_operands = plans[i].count;
        instr->num_phi_incoming = plans[i].count;
        instr->operands_capacity = plans[i].count;
        instr->phi_capacity = plans[i].count;
        plans[i].operands = NULL;
        plans[i].blocks = NULL;
    }
    free(plans);
    return true;

fail:
    for (size_t i = 0; i < num_plans; i++) {
        free(plans[i].operands);
        free(plans[i].blocks);
    }
    free(plans);
    return false;
}

/* Rewrite (or remove) PHI incoming blocks in every successor named by term.
 * Repeated switch destinations are harmless: the first call rewrites all
 * matching incoming entries and subsequent calls find none. */
static bool rewrite_successor_phis(anvil_instr_t *term,
                                   anvil_block_t *old_pred,
                                   anvil_block_t *new_pred)
{
    anvil_block_t *replacement[1] = { new_pred };
    anvil_block_t **new_preds = new_pred ? replacement : NULL;
    size_t num_new_preds = new_pred ? 1 : 0;

    if (!term) return true;
    if (term->op == ANVIL_OP_BR) {
        return rewrite_phi_predecessor(term->true_block, old_pred,
                                       new_preds, num_new_preds);
    } else if (term->op == ANVIL_OP_BR_COND) {
        if (!rewrite_phi_predecessor(term->true_block, old_pred,
                                     new_preds, num_new_preds)) return false;
        if (term->false_block != term->true_block &&
            !rewrite_phi_predecessor(term->false_block, old_pred,
                                     new_preds, num_new_preds)) return false;
    } else if (term->op == ANVIL_OP_SWITCH) {
        if (!rewrite_phi_predecessor(term->true_block, old_pred,
                                     new_preds, num_new_preds)) return false;
        for (size_t i = 0; i < term->num_switch_cases; i++) {
            anvil_block_t *target = term->switch_blocks
                ? term->switch_blocks[i] : NULL;
            if (!switch_target_seen(term, i, target) &&
                !rewrite_phi_predecessor(target, old_pred,
                                         new_preds, num_new_preds)) {
                return false;
            }
        }
    }
    return true;
}

/* Remove a block from the function. Also refreshes func->last_block if the
 * removed block was at the tail. */
static void remove_block(anvil_func_t *func, anvil_block_t *block)
{
    anvil_func_unlink_block(func, block);
}

/* Simplify conditional branch with constant condition */
static bool simplify_const_branch(anvil_block_t *block)
{
    anvil_instr_t *term = block->last;
    if (!term || term->op != ANVIL_OP_BR_COND) return false;
    if (term->num_operands < 1) return false;
    
    anvil_value_t *cond = term->operands[0];
    if (cond->kind != ANVIL_VAL_CONST_INT) return false;
    
    int64_t val = cond->data.i;
    anvil_block_t *target = val ? term->true_block : term->false_block;
    anvil_block_t *dead_target = val ? term->false_block : term->true_block;

    if (dead_target && dead_target != target) {
        rewrite_phi_predecessor(dead_target, block, NULL, 0);
    }

    anvil_opt_make_jump(term, target);

    return true;
}

/* The most instructions if-conversion hoists from both sides together;
 * where a select runs as a branch around a copy, at most one: the select
 * then runs it besides the branch, about the jump or the copy on an edge
 * the branch's paths take, and lets later folds see one value (x ? 32 -
 * clz(x) : 0 is 32 - clz(x)). */
enum { SPECULATION_LIMIT = 8, BRANCH_SELECT_SPECULATION = 1 };

/* Instructions before the side block's terminator, or SIZE_MAX when one
 * may not be speculated, or should not: FP arithmetic and conversions, even
 * where the function does not read the FP environment.  Each takes several
 * cycles on every target; speculated, it runs on both paths of a branch
 * the IR carries no weight for, so one presumed predictable, and where a
 * mask is longer than that branch the select of an arm made for it alone
 * keeps the branch as well (anvil_mir_fp_select_mask_wanted).  An FP
 * compare may run ahead. */
static size_t speculated_count(const anvil_block_t *side)
{
    size_t count = 0;
    for (const anvil_instr_t *instr = side->first; instr && instr != side->last; instr = instr->next) {
        if (!anvil_opt_speculatable(instr) || (anvil_op_has(instr->op, ANVIL_OPF_FP_ENV) && instr->op != ANVIL_OP_FCMP))
            return SIZE_MAX;
        count++;
    }
    return count;
}

/* Where one edge of a two-way branch in `from` leads: straight to a join,
 * or through a block that only `from` enters, holding speculatable work
 * and a branch to the join.  `via` is the join's predecessor on that path. */
static anvil_block_t *two_way_join(anvil_block_t *from, anvil_block_t *side, anvil_block_t **via)
{
    if (side != from && side->last && side->last->op == ANVIL_OP_BR && side->num_preds == 1 && side->preds[0] == from &&
        speculated_count(side) <= SPECULATION_LIMIT) {
        *via = side;
        return side->last->true_block;
    }
    *via = from;
    return side;
}

/* Moves a side block's work before the branch that chose it. */
static void hoist_side(anvil_block_t *side, anvil_instr_t *branch)
{
    while (side->first != side->last) {
        anvil_instr_t *instr = side->first;
        anvil_opt_erase_instr(instr);
        anvil_opt_insert_before(branch, instr);
    }
}

static anvil_value_t *phi_incoming(const anvil_instr_t *phi, const anvil_block_t *block)
{
    for (size_t item = 0; item < phi->num_phi_incoming; item++) {
        if (phi->phi_blocks[item] == block)
            return phi->operands[item];
    }
    return NULL;
}

/* Whether `first` and `second`, at one place in the two sides of a branch,
 * give one value: one pure operation (anvil_opt_same_expression), or a load
 * of one address, type and access, neither volatile. */
static bool same_work(const anvil_instr_t *first, const anvil_instr_t *second)
{
    if (first->op == ANVIL_OP_LOAD)
        return second->op == ANVIL_OP_LOAD && first->num_operands == 1 && second->num_operands == 1 && first->result && second->result &&
               first->operands[0] == second->operands[0] && anvil_types_equal(first->result->type, second->result->type) &&
               !first->memory_access.is_volatile && !second->memory_access.is_volatile &&
               first->memory_access.alignment == second->memory_access.alignment &&
               first->memory_access.alias_class == second->memory_access.alias_class;
    return anvil_opt_same_expression(first, second);
}

/* Whether `first` and `second`, each the last before its side's branch,
 * store to one address with one type and access, neither volatile. */
static bool same_store(const anvil_instr_t *first, const anvil_instr_t *second)
{
    return first->op == ANVIL_OP_STORE && second->op == ANVIL_OP_STORE && first->num_operands == 2 && second->num_operands == 2 &&
           first->operands[1] == second->operands[1] && anvil_types_equal(first->operands[0]->type, second->operands[0]->type) &&
           !first->memory_access.is_volatile && !second->memory_access.is_volatile &&
           first->memory_access.alignment == second->memory_access.alignment &&
           first->memory_access.alias_class == second->memory_access.alias_class;
}

/* The two sides of `block`'s two-way branch when only `block` enters
 * each and neither begins with a PHI; false otherwise. */
static bool branch_sides(anvil_block_t *block, anvil_block_t *sides[2])
{
    anvil_instr_t *term = block->last;
    if (!term || term->op != ANVIL_OP_BR_COND || term->true_block == term->false_block)
        return false;
    sides[0] = term->true_block;
    sides[1] = term->false_block;
    for (size_t side = 0; side < 2; side++)
        if (!sides[side] || sides[side] == block || sides[side]->num_preds != 1 || sides[side]->preds[0] != block || !sides[side]->first ||
            sides[side]->first->op == ANVIL_OP_PHI)
            return false;
    return true;
}

/* The CFG and its loops for one round of merge_sides, built on first use:
 * its moves leave the blocks and edges as they are. */
typedef struct {
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    bool built;
} round_loops_t;

static void round_loops_destroy(round_loops_t *round)
{
    if (round->built) {
        anvil_loop_analysis_destroy(&round->loops);
        anvil_opt_cfg_destroy(&round->cfg);
    }
    round->built = false;
}

/* Whether blocks `a` and `b` lie in one innermost loop (or in none).  False
 * only on allocation failure. */
static bool same_innermost_loop(anvil_func_t *func, round_loops_t *round, const anvil_block_t *a, const anvil_block_t *b, bool *same)
{
    if (!round->built) {
        if (!anvil_opt_cfg_build(func, &round->cfg))
            return false;
        if (!anvil_loop_analysis_build(&round->cfg, &round->loops)) {
            anvil_opt_cfg_destroy(&round->cfg);
            return false;
        }
        round->built = true;
    }
    size_t first = anvil_opt_cfg_index(&round->cfg, a), second = anvil_opt_cfg_index(&round->cfg, b);
    *same = first < round->cfg.count && second < round->cfg.count && round->loops.innermost[first] == round->loops.innermost[second];
    return true;
}

/* Whether the two sides lie in one innermost loop, asked of `loops` the
 * first time (*shared -1) and kept in *shared.  False only on allocation
 * failure. */
static bool sides_share_loop(anvil_func_t *func, round_loops_t *loops, anvil_block_t *const sides[2], int *shared)
{
    bool same = true;
    if (*shared < 0 && !same_innermost_loop(func, loops, sides[0], sides[1], &same))
        return false;
    if (*shared < 0)
        *shared = same;
    return true;
}

/* The pure operations and loads one search of merge_sides compares in
 * each side. */
enum { MERGE_SCAN_LIMIT = 32 };

/* Whether `instr`, in `side`, reads only values defined outside it. */
static bool reads_outside(const anvil_instr_t *instr, const anvil_block_t *side)
{
    for (size_t operand = 0; operand < instr->num_operands; operand++) {
        const anvil_value_t *value = instr->operands[operand];
        if (value->kind == ANVIL_VAL_INSTR && value->data.instr->parent == side)
            return false;
    }
    return true;
}

/* Moves `kept` before the branch `term` and gives its value to the users
 * of `twin`, which goes. */
static void hoist_pair(anvil_func_t *func, anvil_instr_t *term, anvil_instr_t *kept, anvil_instr_t *twin)
{
    anvil_opt_erase_instr(kept);
    anvil_opt_insert_before(term, kept);
    kept->no_wrap &= twin->no_wrap;
    anvil_opt_replace_uses_in_func(func, twin->result, kept->result);
    anvil_opt_erase_instr(twin);
}

/* The last instruction of `side` before its branch that is not pure. */
static anvil_instr_t *last_impure(const anvil_block_t *side)
{
    anvil_instr_t *instr = side->last->prev;
    while (instr && anvil_opt_pure(instr))
        instr = instr->prev;
    return instr;
}

/* Moves the work both sides of `block`'s two-way branch share out of them:
 *     br_cond c, T, F;  T: x = load p; y = gep q, i; ...; store a, y; br J
 *                       F: u = load p; z = gep q, i; ...; store b, z; br J
 * becomes x = load p; y = gep q, i; br_cond c, T, F (F reads x and y), and J
 * begins with store phi [a, T], [b, F], y.  Each path runs the same
 * accesses in the same order: only the branch and pure operations move past
 * them, which read no memory and cannot fault.  Hoisted: loads and pure
 * operations both sides begin with (same_work), and speculatable operations
 * of the same operands, defined outside the sides, anywhere in them (the
 * first MERGE_SCAN_LIMIT of each: an instruction before one may keep its
 * path from reaching it, a call that does not return).
 * Sunk: stores to one address (same_store), each the last of its side but
 * for pure operations, where J has the two sides as its only predecessors
 * and is not the entry, which also runs first without either.  Both sides
 * lie in one innermost loop: a loop's body and its exit share no work (the
 * exit's copy, hoisted, would be computed on every pass and its value
 * kept across the rest of the loop).
 * Returns false (with the context error set) only on allocation failure;
 * *merged tells whether the IR changed. */
static bool merge_sides(anvil_func_t *func, round_loops_t *loops, anvil_block_t *block, bool *merged)
{
    *merged = false;
    anvil_block_t *sides[2];
    if (!branch_sides(block, sides))
        return true;
    /* Asked once, where something would move: most branches share nothing. */
    int shared_loop = -1;
    anvil_instr_t *term = block->last;
    for (;;) {
        anvil_instr_t *first = sides[0]->first, *second = sides[1]->first;
        if (first == sides[0]->last || second == sides[1]->last || !same_work(first, second))
            break;
        if (!sides_share_loop(func, loops, sides, &shared_loop))
            return false;
        if (!shared_loop)
            return true;
        hoist_pair(func, term, first, second);
        *merged = true;
    }
    size_t scanned = 0;
    for (anvil_instr_t *first = sides[0]->first, *next; first != sides[0]->last && scanned++ < MERGE_SCAN_LIMIT; first = next) {
        next = first->next;
        if (!anvil_opt_speculatable(first) || !first->result || !reads_outside(first, sides[0]))
            continue;
        size_t compared = 0;
        for (anvil_instr_t *second = sides[1]->first; second != sides[1]->last && compared++ < MERGE_SCAN_LIMIT; second = second->next) {
            if (anvil_opt_same_expression(first, second)) {
                if (!sides_share_loop(func, loops, sides, &shared_loop))
                    return false;
                if (!shared_loop)
                    return true;
                hoist_pair(func, term, first, second);
                *merged = true;
                break;
            }
        }
    }

    anvil_block_t *join = sides[0]->last->op == ANVIL_OP_BR ? sides[0]->last->true_block : NULL;
    if (!join || join == block || join == func->entry || sides[1]->last->op != ANVIL_OP_BR || sides[1]->last->true_block != join ||
        join->num_preds != 2)
        return true;
    anvil_instr_t *position = join->first;
    while (position->op == ANVIL_OP_PHI)
        position = position->next;
    for (;;) {
        anvil_instr_t *first = last_impure(sides[0]), *second = last_impure(sides[1]);
        if (!first || !second || !same_store(first, second))
            break;
        anvil_value_t *value = first->operands[0];
        if (!anvil_opt_same_operand(value, second->operands[0])) {
            anvil_instr_t *phi = anvil_opt_make_phi(func->owner_ctx, value->type, 2, "sunk");
            if (!phi)
                return false;
            anvil_opt_phi_append(phi, value, sides[0]);
            anvil_opt_phi_append(phi, second->operands[0], sides[1]);
            anvil_opt_insert_before(join->first, phi);
            value = phi->result;
        }
        anvil_opt_erase_instr(first);
        first->operands[0] = value;
        anvil_opt_insert_before(position, first);
        position = first;
        anvil_opt_erase_instr(second);
        /* An address the sides shared, hoisted into `block` and read by the store alone, goes down with it: the
         * access and its address in one block, where loop strength reduction makes a stream of them. */
        anvil_value_t *address = first->operands[1];
        anvil_instr_t *computed = address->kind == ANVIL_VAL_INSTR ? address->data.instr : NULL;
        if (computed && computed->parent == block && anvil_opt_pure(computed) && anvil_opt_count_readers(func, address, 2) == 1) {
            anvil_opt_erase_instr(computed);
            anvil_opt_insert_before(first, computed);
        }
        *merged = true;
    }
    return true;
}

/* The most instructions a chained test's block may hold before its
 * branch: what moves before the first test. */
enum { CHAIN_SPECULATION_LIMIT = 3 };

/* A two-way branch into a block S that only `block` enters, which does
 * a little speculatable work and branches on, one of its targets shared
 * with `block`'s other target X:
 *     block: br c1, S, X       S: br c2, T, X     ->  br (c1 & c2), T, X
 *     block: br c1, X, S       S: br c2, X, T     ->  br (c1 | c2), X, T
 * and with S's targets the other way round, its condition (an integer
 * compare only that branch reads) inverted.  The PHIs of X must take one
 * value from `block` and S; T's take S's from `block` now.  Two tests
 * of a range (`c >= '0' && c <= '9'`) then meet as one AND (strength
 * reduction makes it one compare).  Returns false (context error set)
 * only on allocation failure; *merged tells whether the IR changed. */
static bool merge_condition_chain(anvil_func_t *func, anvil_block_t *block, bool *merged)
{
    *merged = false;
    anvil_instr_t *term = block->last;
    if (!term || term->op != ANVIL_OP_BR_COND || term->num_operands != 1 || term->true_block == term->false_block)
        return true;
    for (int side = 0; side < 2; side++) {
        anvil_block_t *chained = side == 0 ? term->true_block : term->false_block;
        anvil_block_t *shared = side == 0 ? term->false_block : term->true_block;
        anvil_instr_t *test = chained->last;
        if (chained == block || chained == func->entry || chained->num_preds != 1 || chained->preds[0] != block || !test ||
            test->op != ANVIL_OP_BR_COND || test->num_operands != 1 || test->true_block == test->false_block ||
            (test->true_block != shared && test->false_block != shared) || speculated_count(chained) > CHAIN_SPECULATION_LIMIT ||
            (chained->first && chained->first->op == ANVIL_OP_PHI))
            continue;
        anvil_block_t *target = test->true_block == shared ? test->false_block : test->true_block;
        if (target == chained || target == block || target == shared)
            continue;
        bool phis_agree = true;
        for (anvil_instr_t *phi = shared->first; phi && phi->op == ANVIL_OP_PHI && phis_agree; phi = phi->next)
            phis_agree = anvil_opt_same_operand(phi_incoming(phi, block), phi_incoming(phi, chained));
        if (!phis_agree)
            continue;
        /* T is reached when the first test leads into S (c1 on side 0) and
         * the second leads on to T: c2 must say the same (inverted when
         * T is S's false target); side 0 takes T on c1 & c2, side 1 takes
         * X on c1 | c2. */
        bool target_on_true = test->true_block == target;
        bool invert = side == 0 ? !target_on_true : target_on_true;
        anvil_value_t *second = test->operands[0];
        anvil_instr_t *compare = second->kind == ANVIL_VAL_INSTR ? second->data.instr : NULL;
        anvil_op_t inverse = ANVIL_OP_NOP;
        anvil_fcmp_pred_t inverse_pred;
        if (invert && (!compare || compare->parent != chained || !anvil_op_is_compare(compare->op) ||
                       !anvil_opt_inverse_compare(compare->op, compare->fcmp_pred, &inverse, &inverse_pred)))
            continue;
        /* Only tests that become one compare are worth the evaluation of
         * the second on every path; the inverse is tried in place, and an
         * inverted compare must have no other reader. */
        anvil_op_t original = compare ? compare->op : ANVIL_OP_NOP;
        if (invert)
            compare->op = inverse;
        bool combines = anvil_opt_tests_combine(term->operands[0], second, side == 1);
        if (invert)
            compare->op = original;
        if (!combines || (invert && anvil_opt_count_readers(func, second, 2) != 1))
            continue;
        anvil_ctx_t *ctx = func->owner_ctx;
        anvil_instr_t *combined = anvil_opt_make_instr(ctx, side == 0 ? ANVIL_OP_AND : ANVIL_OP_OR, anvil_type_i1(ctx), term->operands[0], second,
                                                       "chain");
        if (!combined)
            return false;
        if (invert)
            compare->op = inverse;
        /* The AND or OR reads the second test on every path, where the
         * no-wrap and exact guarantees held only past the first. */
        for (anvil_instr_t *instr = chained->first; instr != chained->last; instr = instr->next)
            instr->no_wrap = false;
        hoist_side(chained, term);
        anvil_opt_insert_before(term, combined);
        term->operands[0] = combined->result;
        if (side == 0)
            term->true_block = target;
        else
            term->false_block = target;
        for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
            for (size_t item = 0; item < phi->num_phi_incoming; item++)
                if (phi->phi_blocks[item] == chained)
                    phi->phi_blocks[item] = block;
        for (anvil_instr_t *phi = shared->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
            anvil_opt_phi_remove_incoming(phi, chained);
        remove_block(func, chained);
        *merged = true;
        return true;
    }
    return true;
}

/* Whether `arm` is computed on a side (`via`, not the branch's block). */
static bool side_computed(const anvil_value_t *arm, const anvil_block_t *via, const anvil_block_t *block)
{
    return via != block && arm->kind == ANVIL_VAL_INSTR && arm->data.instr && arm->data.instr->parent == via;
}

/* Whether the select of `phi`'s arms that folding `block`'s branch makes
 * prints without a branch (anvil_ctx_select_branchless): its condition the
 * branch's, an FP compare of `block` the select alone then reads where it
 * is the only select (`selects`); its arms computed on the sides or not. */
static bool select_branchless(const anvil_func_t *func, const anvil_block_t *block, const anvil_block_t *via_true, const anvil_block_t *via_false,
                              const anvil_instr_t *phi, size_t selects)
{
    const anvil_value_t *condition = block->last->operands[0];
    const anvil_instr_t *compare = condition->kind == ANVIL_VAL_INSTR ? condition->data.instr : NULL;
    const anvil_value_t *chosen = phi_incoming(phi, via_true), *other = phi_incoming(phi, via_false);
    anvil_select_query_t query = {
        .fp_compare = compare && compare->op == ANVIL_OP_FCMP && compare->parent == block && selects == 1 && anvil_opt_count_readers(func, condition, 2) == 1,
        .predicate = compare ? compare->fcmp_pred : ANVIL_FCMP_FALSE,
        .computed_arms = side_computed(chosen, via_true, block) || side_computed(other, via_false, block),
    };
    return anvil_ctx_select_branchless(func->owner_ctx, phi->result->type, func, &query);
}

/* If-conversion of a two-way branch whose sides do little:
 *     br_cond c, T, F  ->  T/F (speculatable work) ->  J: x = phi [a, T], [b, F]
 * becomes T's and F's work before the branch, x = select c, a, b and a
 * branch to J.  Where the code generator would print a PHI's select as a
 * branch around a copy (select_branchless), the select would run both
 * sides' work and still branch: only sides of at most
 * BRANCH_SELECT_SPECULATION instructions fold there.  Returns false
 * (with the context error set) only on allocation failure; *folded tells
 * whether the IR changed. */
static bool fold_two_way_branch(anvil_func_t *func, anvil_block_t *block, bool *folded)
{
    *folded = false;
    anvil_instr_t *term = block->last;
    if (!term || term->op != ANVIL_OP_BR_COND || term->num_operands != 1 || term->true_block == term->false_block)
        return true;
    anvil_block_t *via_true, *via_false;
    anvil_block_t *join = two_way_join(block, term->true_block, &via_true);
    if (!join || join == block || join != two_way_join(block, term->false_block, &via_false) || via_true == via_false ||
        join->num_preds != 2 || join == func->entry)
        return true;
    /* Each side's count is at most SPECULATION_LIMIT (two_way_join). */
    size_t speculated = (via_true != block ? speculated_count(via_true) : 0) + (via_false != block ? speculated_count(via_false) : 0);
    if (speculated > SPECULATION_LIMIT)
        return true;

    size_t phis = 0, made = 0;
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
        anvil_value_t *chosen = phi_incoming(phi, via_true), *other = phi_incoming(phi, via_false);
        if (!chosen || !other)
            return true;
        made += chosen != other;
        phis++;
    }
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI && speculated > BRANCH_SELECT_SPECULATION; phi = phi->next) {
        if (phi_incoming(phi, via_true) != phi_incoming(phi, via_false) && !select_branchless(func, block, via_true, via_false, phi, made))
            return true;
    }

    /* Create every select before changing anything. */
    anvil_ctx_t *ctx = func->owner_ctx;
    anvil_instr_t **selects = phis ? anvil_ctx_calloc(ctx, phis, sizeof(*selects)) : NULL;
    if (phis && !selects)
        return false;
    size_t index = 0;
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next, index++) {
        anvil_value_t *chosen = phi_incoming(phi, via_true), *other = phi_incoming(phi, via_false);
        if (chosen == other)
            continue;
        anvil_value_t *operands[] = {term->operands[0], chosen, other};
        selects[index] = anvil_instr_create(ctx, ANVIL_OP_SELECT, phi->result->type, phi->result->name);
        if (!selects[index] || !anvil_instr_add_operands(selects[index], operands, 3)) {
            free(selects);
            return false;
        }
    }

    if (via_true != block)
        hoist_side(via_true, term);
    if (via_false != block)
        hoist_side(via_false, term);
    index = 0;
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; index++) {
        anvil_instr_t *next = phi->next;
        anvil_value_t *value = phi_incoming(phi, via_true);
        if (selects[index]) {
            anvil_opt_insert_before(term, selects[index]);
            bool rewritten = false;
            anvil_value_t *simpler = anvil_opt_fold_select(ctx, selects[index], &rewritten);
            value = simpler ? simpler : selects[index]->result;
        }
        anvil_opt_replace_uses_in_func(func, phi->result, value);
        anvil_opt_erase_instr(phi);
        phi = next;
    }
    free(selects);

    anvil_opt_make_jump(term, join);
    if (via_true != block)
        remove_block(func, via_true);
    if (via_false != block)
        remove_block(func, via_false);
    *folded = true;
    return true;
}

static bool is_zero(const anvil_value_t *value)
{
    return value->kind == ANVIL_VAL_CONST_INT && value->data.i == 0;
}

/* A branch on a negated or widened boolean branches on the boolean:
 * c == 0, zext(c) == 0, xor c, true swap the targets; c != 0, zext(c) != 0
 * keep them.  Returns whether the branch changed. */
static bool simplify_branch_condition(anvil_instr_t *term)
{
    if (!term || term->op != ANVIL_OP_BR_COND || term->num_operands != 1)
        return false;
    bool changed = false;
    for (;;) {
        anvil_value_t *cond = term->operands[0];
        if (cond->kind != ANVIL_VAL_INSTR)
            return changed;
        const anvil_instr_t *test = cond->data.instr;
        anvil_value_t *inner = NULL;
        bool negated = false;
        if ((test->op == ANVIL_OP_CMP_EQ || test->op == ANVIL_OP_CMP_NE) && test->num_operands == 2) {
            anvil_value_t *other = is_zero(test->operands[1]) ? test->operands[0] : is_zero(test->operands[0]) ? test->operands[1] : NULL;
            if (other && other->type->kind != ANVIL_TYPE_I1 && other->kind == ANVIL_VAL_INSTR &&
                (other->data.instr->op == ANVIL_OP_ZEXT || other->data.instr->op == ANVIL_OP_SEXT) &&
                other->data.instr->operands[0]->type->kind == ANVIL_TYPE_I1)
                other = other->data.instr->operands[0];
            if (other && other->type->kind == ANVIL_TYPE_I1) {
                inner = other;
                negated = test->op == ANVIL_OP_CMP_EQ;
            }
        } else if (test->op == ANVIL_OP_XOR && test->num_operands == 2 && test->result->type->kind == ANVIL_TYPE_I1 &&
                   test->operands[1]->kind == ANVIL_VAL_CONST_INT && test->operands[1]->data.i != 0) {
            inner = test->operands[0];
            negated = true;
        }
        if (!inner)
            return changed;
        term->operands[0] = inner;
        if (negated)
            anvil_branch_swap_targets(term);
        changed = true;
    }
}

static anvil_value_t *incoming_for(const anvil_instr_t *phi, const anvil_block_t *block)
{
    for (size_t item = 0; item < phi->num_phi_incoming; item++) {
        if (phi->phi_blocks[item] == block)
            return phi->operands[item];
    }
    return NULL;
}

static bool defined_in(const anvil_value_t *value, const anvil_block_t *block)
{
    return value && value->kind == ANVIL_VAL_INSTR && value->data.instr->parent == block;
}

/* Whether the readers the def-use `uses` lists of `value` (defined in
 * `join`) are in `join` or successor PHIs taking it from `join`. */
static bool read_only_through(const anvil_def_use_t *uses, const anvil_value_t *value, const anvil_block_t *join)
{
    size_t index = anvil_def_use_definition(uses, value);
    if (index == SIZE_MAX)
        return false;
    for (size_t use = uses->use_offsets[index]; use < uses->use_offsets[index + 1]; use++) {
        const anvil_instr_t *user = uses->instructions[uses->users[use]];
        if (user->parent == join)
            continue;
        for (size_t operand = 0; operand < user->num_operands; operand++)
            if (user->operands[operand] == value && (user->op != ANVIL_OP_PHI || user->phi_blocks[operand] != join))
                return false;
    }
    return true;
}

/* The def-use of the function, built on first use by the threading of one
 * round of the pass (the IR does not change before its first thread, after
 * which the round starts again). */
typedef struct {
    anvil_def_use_t uses;
    bool built;
} round_uses_t;

static const anvil_def_use_t *round_uses(anvil_func_t *func, round_uses_t *round)
{
    if (!round->built && !anvil_def_use_build(func, &round->uses))
        return NULL;
    round->built = true;
    return &round->uses;
}

static void round_uses_destroy(round_uses_t *round)
{
    if (round->built)
        anvil_def_use_destroy(&round->uses);
    round->built = false;
}

/* Whether every value `join` defines is read only in `join` or by successor
 * PHIs taking it from `join`. */
static bool defined_only_through(const anvil_def_use_t *uses, const anvil_block_t *join)
{
    for (const anvil_instr_t *instr = join->first; instr; instr = instr->next)
        if (instr->result && !read_only_through(uses, instr->result, join))
            return false;
    return true;
}


/* The value `phi`, in a successor of `join`, takes once the edge from
 * `from` skips `join`: what it took from `join`, through `join`'s PHI;
 * NULL when that is another value `join` computes. */
static anvil_value_t *threaded_value(const anvil_instr_t *phi, const anvil_block_t *join, const anvil_block_t *from)
{
    anvil_value_t *through = incoming_for(phi, join);
    if (through && through->kind == ANVIL_VAL_INSTR && through->data.instr->parent == join)
        through = through->data.instr->op == ANVIL_OP_PHI ? incoming_for(through->data.instr, from) : NULL;
    return through;
}

/* Redirects `from`'s edge into `join` to `target`: the values `join`'s
 * PHIs had for it flow into `target`'s PHIs (all allocated before any edge
 * changes), and `join`'s PHIs drop it.  False only on allocation failure. */
static bool redirect_through(anvil_ctx_t *ctx, anvil_block_t *join, anvil_block_t *from, anvil_block_t *target)
{
    for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
        if (!anvil_opt_phi_reserve(ctx, phi, phi->num_phi_incoming + 1))
            return false;
    }
    for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
        phi->operands[phi->num_phi_incoming] = threaded_value(phi, join, from);
        phi->phi_blocks[phi->num_phi_incoming++] = from;
        phi->num_operands = phi->num_phi_incoming;
    }
    anvil_opt_redirect_edge(from->last, join, target);
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
        anvil_opt_phi_remove_incoming(phi, from);
    return true;
}

/* Where an operand is read: a PHI's at the end of its incoming block. */
static anvil_block_t *use_block(const anvil_instr_t *user, size_t operand)
{
    return user->op == ANVIL_OP_PHI ? user->phi_blocks[operand] : user->parent;
}

enum { REGION_REACHED = 1, REGION_DOMINATED = 2 };

/* Marks, by CFG index, the blocks `target` reaches without passing `join`,
 * and of those the ones `target` dominates.  False only on allocation
 * failure. */
static bool mark_region(anvil_ctx_t *ctx, const anvil_opt_cfg_t *cfg, size_t join, size_t target, unsigned char *mark)
{
    size_t *stack = anvil_ctx_calloc(ctx, cfg->count, sizeof(*stack));
    if (!stack)
        return false;
    memset(mark, 0, cfg->count);
    size_t depth = 0;
    mark[target] = REGION_REACHED;
    stack[depth++] = target;
    while (depth) {
        size_t block = stack[--depth];
        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++) {
            size_t successor = cfg->successors[edge];
            if (successor != join && !mark[successor]) {
                mark[successor] = REGION_REACHED;
                stack[depth++] = successor;
            }
        }
    }
    free(stack);
    /* In reverse postorder a block's immediate dominator comes first: a
     * block of the region is dominated by `target` when it is `target` or
     * its immediate dominator is (the tree walked only for one outside the
     * region, `join`'s side of a loop), one step each instead of a walk up
     * the tree per block. */
    for (size_t rank = 0; rank < cfg->reachable_count; rank++) {
        size_t block = cfg->rpo[rank], up = cfg->idom[block];
        if (!mark[block])
            continue;
        if (block == target || (up < cfg->count && mark[up] ? mark[up] == REGION_DOMINATED : anvil_opt_cfg_dominates(cfg, target, block)))
            mark[block] = REGION_DOMINATED;
    }
    return true;
}

/* A block outside the snapshot counts as reached: nothing is assumed of it. */
static unsigned char region_of(const anvil_opt_cfg_t *cfg, const unsigned char *mark, const anvil_block_t *block)
{
    size_t index = anvil_opt_cfg_index(cfg, block);
    return index < cfg->count ? mark[index] : REGION_REACHED;
}

/* The k-th PHI of `join`, or SIZE_MAX when `value` is not one. */
static size_t join_phi_index(const anvil_block_t *join, const anvil_value_t *value)
{
    if (value->kind != ANVIL_VAL_INSTR || value->data.instr->parent != join || value->data.instr->op != ANVIL_OP_PHI)
        return SIZE_MAX;
    size_t k = 0;
    for (const anvil_instr_t *phi = join->first; phi != value->data.instr; phi = phi->next)
        k++;
    return k;
}

/* Which PHIs of `join` the edge from `from`, sent to `target` instead,
 * leaves read where they no longer hold: a use `target` dominates (and
 * `target` has `join` as its only predecessor) can read a new PHI of
 * `target` (needs[k]); a use elsewhere on a path from `target` cannot.
 * Uses in `join`, and its PHIs' values from `from` (that edge goes away),
 * are unaffected.  When `from` itself lies on a path from `target`, a value
 * of `join` there may be one the threaded edge skipped: the edge may then
 * carry none. */
static bool repairable(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const unsigned char *mark, anvil_block_t *join, anvil_block_t *from,
                       anvil_block_t *target, bool *needs)
{
    bool single = target->num_preds == 1 && target->preds[0] == join;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (const anvil_instr_t *user = block->first; user; user = user->next) {
            for (size_t operand = 0; operand < user->num_operands; operand++) {
                size_t k = join_phi_index(join, user->operands[operand]);
                anvil_block_t *at = k == SIZE_MAX ? NULL : use_block(user, operand);
                if (!at || at == join || (user->parent == join && at == from))
                    continue;
                unsigned char region = region_of(cfg, mark, at);
                if (region == REGION_DOMINATED && single)
                    needs[k] = true;
                else if (region)
                    return false;
            }
        }
    }
    for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
        if (!threaded_value(phi, join, from))
            return false;  /* it took a value `join` computes, not a PHI */
    }
    if (!region_of(cfg, mark, from))
        return true;
    size_t k = 0;
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next, k++) {
        if (needs[k] && defined_in(incoming_for(phi, from), join))
            return false;
    }
    for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next) {
        if (defined_in(threaded_value(phi, join, from), join))
            return false;
    }
    return true;
}

/* Threads `from`'s edge to `target` (redirect_through); each PHI of `join`
 * marked in `needs` gets a PHI in `target` (its value from `join`, or the
 * one it took from `from`) that its uses `target` dominates read instead.
 * Everything is allocated before the IR changes.  False only on allocation
 * failure. */
static bool redirect_repairing(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const unsigned char *mark, anvil_block_t *join,
                               anvil_block_t *from, anvil_block_t *target, const bool *needs, size_t phi_count)
{
    anvil_ctx_t *ctx = func->owner_ctx;
    anvil_instr_t **repairs = anvil_ctx_calloc(ctx, phi_count, sizeof(*repairs));
    if (!repairs)
        return false;
    size_t k = 0;
    for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next, k++) {
        if (!needs[k])
            continue;
        anvil_instr_t *repair = anvil_opt_make_phi(ctx, phi->result->type, 2, phi->result->name);
        if (!repair) {
            free(repairs);
            return false;
        }
        anvil_opt_phi_append(repair, phi->result, join);
        anvil_opt_phi_append(repair, incoming_for(phi, from), from);
        repairs[k] = repair;
    }
    if (!redirect_through(ctx, join, from, target)) {
        free(repairs);
        return false;
    }
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *user = block->first; user; user = user->next) {
            for (size_t operand = 0; operand < user->num_operands; operand++) {
                size_t index = join_phi_index(join, user->operands[operand]);
                if (index != SIZE_MAX && repairs[index] && region_of(cfg, mark, use_block(user, operand)) == REGION_DOMINATED)
                    user->operands[operand] = repairs[index]->result;
            }
        }
    }
    for (k = phi_count; k-- > 0;) {
        if (repairs[k])
            anvil_opt_insert_before(target->first, repairs[k]);
    }
    free(repairs);
    return true;
}

/* The CFG facts threading one join's edges needs, made on first use. */
typedef struct {
    anvil_opt_cfg_t cfg;
    bool built;
    unsigned char *mark;
    bool *needs;
    size_t phi_count;
} thread_state_t;

static void thread_state_destroy(thread_state_t *state)
{
    free(state->mark);
    free(state->needs);
    if (state->built)
        anvil_opt_cfg_destroy(&state->cfg);
}

static bool any_needed(const bool *needs, size_t count)
{
    for (size_t k = 0; k < count; k++)
        if (needs[k])
            return true;
    return false;
}

/* Whether threading `from`'s edge enters the loop `join` heads past its
 * header: `from` lies outside it (join does not dominate it) and the
 * target reaches one of its back edges.  That rotates the loop, which loop
 * passes do not expect from CFG cleanup. */
static bool rotates_loop(const anvil_opt_cfg_t *cfg, const unsigned char *mark, const anvil_block_t *join, const anvil_block_t *from)
{
    size_t header = anvil_opt_cfg_index(cfg, join), source = anvil_opt_cfg_index(cfg, from);
    if (header >= cfg->count || source >= cfg->count || anvil_opt_cfg_dominates(cfg, header, source))
        return false;
    for (size_t edge = cfg->predecessor_offsets[header]; edge < cfg->predecessor_offsets[header + 1]; edge++) {
        size_t latch = cfg->predecessors[edge];
        if (anvil_opt_cfg_dominates(cfg, header, latch) && mark[latch])
            return true;
    }
    return false;
}

/* Whether every loop keeps one entry once `from`'s edge into `join` goes
 * straight to `target` (`mark`: the region mark_region gives them).  An
 * edge from outside a loop `join` heads into the part of its body
 * `target` leads to (rotates_loop) makes `target` a second entry, unless
 * `from` is the header's only predecessor outside the loop: then
 * `target` becomes its single entry and `join` part of its body. */
static bool keeps_single_entry(const anvil_opt_cfg_t *cfg, const unsigned char *mark, const anvil_block_t *join, const anvil_block_t *from)
{
    if (!rotates_loop(cfg, mark, join, from))
        return true;
    size_t header = anvil_opt_cfg_index(cfg, join), source = anvil_opt_cfg_index(cfg, from);
    for (size_t edge = cfg->predecessor_offsets[header]; edge < cfg->predecessor_offsets[header + 1]; edge++) {
        size_t predecessor = cfg->predecessors[edge];
        if (predecessor != source && !anvil_opt_cfg_dominates(cfg, header, predecessor))
            return false;
    }
    return true;
}

/* The CFG of `func` with `join`'s PHI count, built on the state's first
 * use, and the region from `join` through `target` marked.  False only on
 * allocation failure. */
static bool thread_state_mark(anvil_func_t *func, thread_state_t *state, anvil_block_t *join, anvil_block_t *target)
{
    anvil_ctx_t *ctx = func->owner_ctx;
    if (!state->built) {
        for (anvil_instr_t *phi = join->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
            state->phi_count++;
        if (!anvil_opt_cfg_build(func, &state->cfg))
            return false;
        state->built = true;
        state->mark = anvil_ctx_calloc(ctx, state->cfg.count, sizeof(*state->mark));
        state->needs = anvil_ctx_calloc(ctx, state->phi_count ? state->phi_count : 1, sizeof(*state->needs));
        if (!state->mark || !state->needs)
            return false;
    }
    memset(state->needs, 0, (state->phi_count ? state->phi_count : 1) * sizeof(*state->needs));
    return mark_region(ctx, &state->cfg, anvil_opt_cfg_index(&state->cfg, join), anvil_opt_cfg_index(&state->cfg, target), state->mark);
}

/* Sends `from`'s edge into `join` straight to `target` where the join's
 * PHIs can be repaired (repairable) and every loop keeps one entry
 * (keeps_single_entry); *threaded tells whether it did.  False only on
 * allocation failure. */
static bool try_thread(anvil_func_t *func, thread_state_t *state, anvil_block_t *join, anvil_block_t *from, anvil_block_t *target, bool *threaded)
{
    anvil_ctx_t *ctx = func->owner_ctx;
    *threaded = false;
    if (!join->first || join->first->op != ANVIL_OP_PHI) {
        /* Without PHIs, what `join` defines is read only inside it or by
         * successor PHIs taking it from `join` (the callers' condition:
         * an empty join, or decided_edges' read_only_through), so no use
         * past it needs a repair: only target's PHIs need a value for it. */
        for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
            if (!threaded_value(phi, join, from))
                return true;
        if (!thread_state_mark(func, state, join, target))
            return false;
        if (!keeps_single_entry(&state->cfg, state->mark, join, from))
            return true;
        if (!redirect_through(ctx, join, from, target))
            return false;
        *threaded = true;
        return true;
    }
    if (!thread_state_mark(func, state, join, target))
        return false;
    if (!repairable(func, &state->cfg, state->mark, join, from, target, state->needs) ||
        (any_needed(state->needs, state->phi_count) && rotates_loop(&state->cfg, state->mark, join, from)) ||
        !keeps_single_entry(&state->cfg, state->mark, join, from))
        return true;
    if (!redirect_repairing(func, &state->cfg, state->mark, join, from, target, state->needs, state->phi_count))
        return false;
    *threaded = true;
    return true;
}

/* Jump threading on a known outcome.  `join` holds PHIs, at most one
 * comparison of a PHI with a constant, and a two-way branch on it (or on an
 * i1 PHI): a predecessor bringing a constant decides the branch, so its
 * edge goes straight to the chosen successor.  The PHIs may be read past
 * the branch where `repairable` allows (a loop's body and exit read its
 * header's PHIs).  Returns false (context error set) only on allocation
 * failure; *threaded tells whether the IR changed. */
static bool thread_known_branch(anvil_func_t *func, round_uses_t *round, anvil_block_t *join, bool *threaded)
{
    *threaded = false;
    anvil_instr_t *term = join->last;
    if (!term || term->op != ANVIL_OP_BR_COND || term->true_block == term->false_block || !join->first ||
        join->first->op != ANVIL_OP_PHI)
        return true;
    anvil_instr_t *compare = term->prev && term->prev->op != ANVIL_OP_PHI ? term->prev : NULL;
    if (compare && (compare->prev && compare->prev->op != ANVIL_OP_PHI))
        return true;
    anvil_instr_t *decided = NULL;   /* the PHI the branch depends on */
    anvil_value_t *constant = NULL;
    if (compare) {
        if (term->operands[0] != compare->result || compare->num_operands != 2 || !anvil_op_is_compare(compare->op))
            return true;
        for (size_t operand = 0; operand < 2; operand++) {
            anvil_value_t *value = compare->operands[operand];
            if (value->kind == ANVIL_VAL_INSTR && value->data.instr->parent == join && value->data.instr->op == ANVIL_OP_PHI &&
                compare->operands[1 - operand]->kind == ANVIL_VAL_CONST_INT) {
                decided = value->data.instr;
                constant = compare->operands[1 - operand];
            }
        }
    } else if (term->operands[0]->kind == ANVIL_VAL_INSTR && term->operands[0]->data.instr->parent == join) {
        decided = term->operands[0]->data.instr;
    }
    bool constant_incoming = false;
    for (size_t item = 0; decided && item < decided->num_phi_incoming; item++)
        constant_incoming |= decided->operands[item]->kind == ANVIL_VAL_CONST_INT;
    if (!constant_incoming)
        return true;
    if (compare) {
        const anvil_def_use_t *uses = round_uses(func, round);
        if (!uses)
            return false;
        if (!read_only_through(uses, compare->result, join))
            return true;
    }
    anvil_ctx_t *ctx = func->owner_ctx;
    thread_state_t state = {0};
    bool ok = true;
    for (size_t item = 0; item < decided->num_phi_incoming && ok && !*threaded; item++) {
        anvil_block_t *from = decided->phi_blocks[item];
        anvil_value_t *value = decided->operands[item];
        if (value->kind != ANVIL_VAL_CONST_INT || !from->last || from == join)
            continue;
        bool taken;
        if (compare) {
            anvil_value_t *left = compare->operands[0] == decided->result ? value : constant;
            anvil_value_t *right = compare->operands[0] == decided->result ? constant : value;
            anvil_value_t *outcome = anvil_opt_fold_integer(ctx, compare, left, right);
            if (!outcome || outcome->kind != ANVIL_VAL_CONST_INT)
                continue;
            taken = outcome->data.i != 0;
        } else {
            taken = value->data.i != 0;
        }
        anvil_block_t *target = taken ? term->true_block : term->false_block;
        /* A predecessor that already has an edge to the target gets no
         * second one: the two paths would collapse into one predecessor,
         * and ANVIL's PHIs and backends key incoming values by predecessor
         * block, so that is not representable without a select or a split
         * edge. */
        if (target == join || anvil_opt_branches_to(from, target))
            continue;
        ok = try_thread(func, &state, join, from, target, threaded);  /* threaded: predecessor lists are stale */
    }
    thread_state_destroy(&state);
    return ok;
}


/* The most times one run of the pass solves the value facts for
 * threading (each solve threads every edge it decides); the cleanup after
 * SCCP (anvil_opt_clean_cfg) solves none, the pipeline's own run following. */
enum { RANGE_SOLVE_LIMIT = 8 };

/* One edge the value facts decide: `from`'s edge into `join`, whose
 * branch `term` then takes its true side when `taken`. */
typedef struct {
    anvil_block_t *join, *from;
    anvil_instr_t *term;
    bool taken;
} ranged_edge_t;

/* The integer compare a join with two or more predecessors holds after its
 * PHIs, if any, and before the two-way branch on it, which is all it holds;
 * NULL for any other block. */
static anvil_instr_t *ranged_compare(const anvil_block_t *join)
{
    anvil_instr_t *term = join->last;
    anvil_instr_t *compare = term && term->prev && term->prev->op != ANVIL_OP_PHI ? term->prev : NULL;
    if (!term || term->op != ANVIL_OP_BR_COND || term->true_block == term->false_block || !compare || compare->num_operands != 2 ||
        !anvil_op_is_compare(compare->op) || term->operands[0] != compare->result || (compare->prev && compare->prev->op != ANVIL_OP_PHI) ||
        join->num_preds < 2)
        return NULL;
    return compare;
}

/* The edges into `join` on which the facts decide its branch, appended to
 * edges[*count].  `join` holds a ranged_compare read only by its branch and
 * by successor PHIs taking it from `join`; an operand that is a PHI of
 * `join` is read as its value from each edge (a range a dominating test
 * leaves, `x > 10` then `x > 5`). */
static void decided_edges(const anvil_value_facts_t *facts, const anvil_def_use_t *uses, anvil_block_t *join, ranged_edge_t *edges,
                          size_t *count)
{
    anvil_instr_t *term = join->last;
    anvil_instr_t *compare = ranged_compare(join);
    if (!compare || !read_only_through(uses, compare->result, join))
        return;
    for (size_t p = 0; p < join->num_preds; p++) {
        anvil_block_t *from = join->preds[p];
        if (from == join || !from->last)
            continue;
        anvil_int_facts_t sides[2];
        bool known_sides = true;
        for (size_t operand = 0; operand < 2 && known_sides; operand++) {
            const anvil_value_t *value = compare->operands[operand];
            if (value->kind == ANVIL_VAL_INSTR && value->data.instr->parent == join)
                value = incoming_for(value->data.instr, from);
            known_sides = value != NULL;
            if (value)
                sides[operand] = anvil_opt_facts_on_edge(facts, value, from, join);
        }
        int known = known_sides ? anvil_opt_facts_decide(compare->op, sides[0], sides[1]) : -1;
        if (known >= 0)
            edges[(*count)++] = (ranged_edge_t){ join, from, term, known != 0 };
    }
}

/* Jump threading on value facts: a predecessor on whose edge the facts
 * decide a join's branch (decided_edges) goes straight to the successor it
 * chooses.  Without a ranged_compare in the function nothing is solved;
 * otherwise the facts of the compares and of the branches into their
 * joins are solved once (anvil_opt_value_facts_for) and every decided
 * edge is threaded:
 * threading an edge only moves the executions crossing it onto the new
 * one, so an edge still there is crossed by fewer executions and keeps its
 * decision, and the branch still chooses its side (whichever block it
 * names by then).  *solves is how many more solves this run may make.
 * Returns false (context error set) only on allocation failure; *threaded
 * tells whether the IR changed. */
static bool thread_ranged_branches(anvil_func_t *func, round_uses_t *round, unsigned *solves, bool *threaded)
{
    *threaded = false;
    if (!*solves)
        return true;
    size_t candidates = 0, joins = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        candidates += block->num_preds;
        joins += ranged_compare(block) != NULL;
    }
    if (!joins)
        return true;
    (*solves)--;
    const anvil_def_use_t *uses = round_uses(func, round);
    anvil_opt_cfg_t cfg;
    if (!uses || !anvil_opt_cfg_build(func, &cfg))
        return false;
    const anvil_value_t **queries = anvil_ctx_calloc(func->owner_ctx, joins + candidates, sizeof(*queries));
    size_t asked = 0;
    for (anvil_block_t *block = func->blocks; block && queries; block = block->next) {
        anvil_instr_t *compare = ranged_compare(block);
        if (!compare)
            continue;
        queries[asked++] = compare->result;
        for (size_t p = 0; p < block->num_preds; p++) {
            const anvil_instr_t *branch = block->preds[p]->last;
            if (branch && (branch->op == ANVIL_OP_BR_COND || branch->op == ANVIL_OP_SWITCH) && branch->num_operands)
                queries[asked++] = branch->operands[0];
        }
    }
    anvil_value_facts_t *facts = queries ? anvil_opt_value_facts_for(func, uses, &cfg, queries, asked) : NULL;
    free(queries);
    ranged_edge_t *edges = facts ? anvil_ctx_calloc(func->owner_ctx, candidates ? candidates : 1, sizeof(*edges)) : NULL;
    size_t count = 0;
    if (edges) {
        for (anvil_block_t *block = func->blocks; block; block = block->next)
            decided_edges(facts, uses, block, edges, &count);
    }
    anvil_opt_value_facts_destroy(facts);
    anvil_opt_cfg_destroy(&cfg);
    round_uses_destroy(round);
    if (!edges)
        return false;
    bool ok = true;
    for (size_t k = 0; k < count && ok; k++) {
        ranged_edge_t *edge = &edges[k];
        anvil_instr_t *term = edge->term;
        anvil_block_t *target = edge->taken ? term->true_block : term->false_block;
        if (edge->join->last != term || term->true_block == term->false_block || target == edge->join ||
            !anvil_opt_branches_to(edge->from, edge->join) || anvil_opt_branches_to(edge->from, target))
            continue;
        thread_state_t thread = {0};
        bool done;
        ok = try_thread(func, &thread, edge->join, edge->from, target, &done);
        thread_state_destroy(&thread);
        *threaded |= done;
    }
    free(edges);
    return ok;
}

/* The most pure instructions sunk out of a join block before threading. */
enum { SINK_LIMIT = 8 };

/* The copies of the first `made` instructions sunk into one successor. */
typedef struct {
    anvil_instr_t *const *originals;
    anvil_instr_t *const *copies;
    size_t made;
} sink_copies;

/* What a copy sunk into the successor reads for `operand`: an earlier sunk
 * instruction's copy there, otherwise the operand itself. */
static anvil_value_t *sunk_operand(void *state, anvil_value_t *operand)
{
    const sink_copies *sunk = state;
    for (size_t earlier = 0; earlier < sunk->made; earlier++)
        if (operand == sunk->originals[earlier]->result)
            return sunk->copies[earlier]->result;
    return operand;
}

/* Moves the pure instructions of `join` (before its two-way branch) into
 * both successors, a copy in each, so the join holds only its branch and a
 * threaded edge skips nothing.  Each successor must have `join` as its only
 * predecessor, and the instructions be read only inside `join` or by those
 * two blocks.  *sunk tells whether it happened; false only on allocation
 * failure (every copy is made before anything changes). */
static bool sink_into_successors(anvil_func_t *func, anvil_block_t *join, bool *sunk)
{
    *sunk = false;
    anvil_instr_t *term = join->last, *originals[SINK_LIMIT];
    size_t count = 0;
    anvil_block_t *sides[2] = {term->true_block, term->false_block};
    for (size_t side = 0; side < 2; side++)
        if (!sides[side] || sides[side] == join || sides[side]->num_preds != 1 || sides[side]->preds[0] != join ||
            (sides[side]->first && sides[side]->first->op == ANVIL_OP_PHI))
            return true;
    for (anvil_instr_t *instr = join->first; instr != term; instr = instr->next) {
        if (instr->op == ANVIL_OP_PHI || !anvil_opt_pure(instr) || !instr->result || count == SINK_LIMIT)
            return true;
        originals[count++] = instr;
    }
    if (!count)
        return true;
    for (const anvil_block_t *block = func->blocks; block; block = block->next) {
        if (block == join || block == sides[0] || block == sides[1])
            continue;
        for (const anvil_instr_t *user = block->first; user; user = user->next)
            for (size_t o = 0; o < user->num_operands; o++)
                for (size_t k = 0; k < count; k++)
                    if (user->operands[o] == originals[k]->result)
                        return true;
    }
    for (size_t k = 0; k < count; k++)
        for (size_t o = 0; o < term->num_operands; o++)
            if (term->operands[o] == originals[k]->result)
                return true;

    anvil_ctx_t *ctx = func->owner_ctx;
    anvil_instr_t *copies[2][SINK_LIMIT];
    for (size_t side = 0; side < 2; side++) {
        for (size_t k = 0; k < count; k++) {
            sink_copies made = {originals, copies[side], k};
            if (!(copies[side][k] = anvil_opt_clone_instr(ctx, originals[k], sunk_operand, NULL, &made)))
                return false;
        }
    }
    for (size_t side = 0; side < 2; side++) {
        anvil_instr_t *position = sides[side]->first;
        for (size_t k = 0; k < count; k++)
            anvil_opt_insert_before(position, copies[side][k]);
        for (anvil_instr_t *user = position; user; user = user->next)
            for (size_t o = 0; o < user->num_operands; o++)
                for (size_t k = 0; k < count; k++)
                    if (user->operands[o] == originals[k]->result)
                        user->operands[o] = copies[side][k]->result;
    }
    for (size_t k = count; k-- > 0;)
        anvil_opt_erase_instr(originals[k]);
    *sunk = true;
    return true;
}

/* The value the branch condition `cond` has on the edge from `from` into
 * `join`: `from` branches on it, or `join` is reached from a block that
 * does through blocks with one predecessor each.  -1 when unknown. */
static int edge_implies(const anvil_value_t *cond, const anvil_block_t *from, const anvil_block_t *join)
{
    const anvil_block_t *into = join, *block = from;
    for (unsigned depth = 0; block && depth < 8; depth++) {
        const anvil_instr_t *term = block->last;
        if (term && term->op == ANVIL_OP_BR_COND && term->num_operands && term->operands[0] == cond)
            return anvil_opt_branch_outcome(block, into);
        if (block->num_preds != 1 || !block->preds)
            return -1;
        into = block;
        block = block->preds[0];
    }
    return -1;
}

/* Jump threading on an earlier test of the same condition.  `join` holds
 * only PHIs read through it and a two-way branch on a condition computed
 * elsewhere (a loop's exit test of the value its loop tested): an edge that
 * implies the condition goes straight to the successor it chooses.  Returns
 * false (context error set) only on allocation failure. */
static bool thread_implied_branch(anvil_func_t *func, round_uses_t *round, anvil_block_t *join, bool *threaded)
{
    *threaded = false;
    anvil_instr_t *term = join->last;
    if (!term || term->op != ANVIL_OP_BR_COND || term->true_block == term->false_block || !term->num_operands)
        return true;
    const anvil_value_t *cond = term->operands[0];
    if (cond->kind == ANVIL_VAL_INSTR && cond->data.instr && cond->data.instr->parent == join)
        return true;
    bool any_known = false;
    for (size_t p = 0; p < join->num_preds && !any_known; p++)
        any_known = join->preds[p] != join && edge_implies(cond, join->preds[p], join) >= 0;
    if (!any_known)
        return true;
    /* Pure work before the branch moves into the successors first. */
    bool pure_work = false;
    for (anvil_instr_t *instr = join->first; instr != term; instr = instr->next)
        pure_work |= instr->op != ANVIL_OP_PHI;
    if (pure_work) {
        bool sunk;
        if (!sink_into_successors(func, join, &sunk))
            return false;
        if (!sunk)
            return true;
        *threaded = true;
        return true;  /* the next round threads the emptied join */
    }
    /* PHIs read only through the join let it go with its last edge. */
    const anvil_def_use_t *uses = round_uses(func, round);
    if (!uses)
        return false;
    bool contained = defined_only_through(uses, join);
    thread_state_t state = {0};
    bool ok = true;
    for (size_t p = 0; p < join->num_preds && ok && !*threaded; p++) {
        anvil_block_t *from = join->preds[p];
        int known = from == join ? -1 : edge_implies(cond, from, join);
        if (known < 0)
            continue;
        anvil_block_t *target = known ? term->true_block : term->false_block;
        if (target == join || anvil_opt_branches_to(from, target))
            continue;
        ok = try_thread(func, &state, join, from, target, threaded);
        if (*threaded && contained && join->num_preds == 1 && join != func->entry) {
            /* Its last edge went: the join goes now, with its PHI entries in
             * the successors (nothing to allocate). */
            (void)rewrite_successor_phis(term, join, NULL);
            remove_block(func, join);
        }
    }
    thread_state_destroy(&state);
    return ok;  /* threaded: predecessor lists are now stale */
}

static void release_loops(anvil_opt_cfg_t *cfg, anvil_loop_analysis_t *loops, bool analysed)
{
    if (!analysed)
        return;
    anvil_loop_analysis_destroy(loops);
    anvil_opt_cfg_destroy(cfg);
}

/* Merge block with its single successor if possible */
static bool try_merge_blocks(anvil_func_t *func, anvil_block_t *block)
{
    anvil_instr_t *term = block->last;
    if (!term || term->op != ANVIL_OP_BR) return false;
    
    anvil_block_t *succ = term->true_block;
    if (!succ) return false;
    
    /* Don't merge entry block's successor if it has multiple preds */
    if (count_preds(func, succ) != 1) return false;
    
    /* With one predecessor every PHI has one value: use it directly. */
    while (succ->first && succ->first->op == ANVIL_OP_PHI) {
        anvil_instr_t *phi = succ->first;
        if (phi->num_phi_incoming != 1 || phi->phi_blocks[0] != block) return false;
        anvil_opt_replace_uses_in_func(func, phi->result, phi->operands[0]);
        anvil_opt_erase_instr(phi);
    }
    
    /* Don't merge block with itself */
    if (block == succ) return false;

    /* The entry block can be a loop target but must stay first. */
    if (succ == func->entry) return false;
    
    /* Remove the branch instruction */
    if (term->prev) {
        term->prev->next = NULL;
        block->last = term->prev;
    } else {
        block->first = NULL;
        block->last = NULL;
    }
    
    /* Move all instructions from successor to this block */
    if (succ->first) {
        if (block->last) {
            block->last->next = succ->first;
            succ->first->prev = block->last;
        } else {
            block->first = succ->first;
        }
        block->last = succ->last;
        
        /* Update parent pointers */
        for (anvil_instr_t *instr = succ->first; instr; instr = instr->next) {
            instr->parent = block;
        }
    }

    /* The moved terminator now leaves `block`, not the removed `succ`.  The
     * two ran equally often, so either one's coldness is the block's. */
    (void)rewrite_successor_phis(block->last, succ, block);
    block->cold |= succ->cold;
    
    /* Update branches to successor to point to this block */
    replace_branch_target(func, succ, block);
    
    /* Remove successor block */
    remove_block(func, succ);
    
    return true;
}

static anvil_pass_result_t simplify_cfg(anvil_func_t *func, unsigned ranged_solves)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks) return ANVIL_PASS_RUN_UNCHANGED;
    
    bool changed = false;
    bool any_changed;
    
    do {
        any_changed = false;

        block_index_t index;
        if (!block_index_build(func, &index)) return ANVIL_PASS_RUN_ERROR;

        /* Refresh predecessor cache before any per-block queries. */
        if (!recompute_preds(func, &index)) {
            block_index_destroy(&index);
            return ANVIL_PASS_RUN_ERROR;
        }

        /* Simplify constant conditional branches */
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            if (simplify_const_branch(block)) {
                any_changed = true;
                changed = true;
            }
        }

        if (any_changed) {
            block_index_destroy(&index);
            continue;
        }

        /* Branches on negated booleans, and on values a predecessor
         * already decides. */
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            if (simplify_branch_condition(block->last)) {
                any_changed = true;
                changed = true;
            }
        }
        /* Tests chained through a block that only tests become one, before
         * threading takes the chain's edges apart. */
        for (anvil_block_t *block = func->blocks; block && !any_changed; block = block->next) {
            bool merged;
            if (!merge_condition_chain(func, block, &merged)) {
                block_index_destroy(&index);
                return ANVIL_PASS_RUN_ERROR;
            }
            if (merged) {
                any_changed = true;
                changed = true;
            }
        }
        round_uses_t round = {0};
        for (anvil_block_t *block = func->blocks; block && !any_changed; block = block->next) {
            bool threaded;
            if (!thread_known_branch(func, &round, block, &threaded) || (!threaded && !thread_implied_branch(func, &round, block, &threaded))) {
                round_uses_destroy(&round);
                block_index_destroy(&index);
                return ANVIL_PASS_RUN_ERROR;
            }
            if (threaded) {
                any_changed = true;
                changed = true;
            }
        }
        if (!any_changed) {
            bool threaded;
            if (!thread_ranged_branches(func, &round, &ranged_solves, &threaded)) {
                round_uses_destroy(&round);
                block_index_destroy(&index);
                return ANVIL_PASS_RUN_ERROR;
            }
            any_changed |= threaded;
            changed |= threaded;
        }
        round_uses_destroy(&round);

        if (any_changed) {
            block_index_destroy(&index);
            continue;
        }

        /* The work both sides of a two-way branch share leaves them. */
        round_loops_t side_loops = {0};
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            bool merged;
            if (!merge_sides(func, &side_loops, block, &merged)) {
                round_loops_destroy(&side_loops);
                block_index_destroy(&index);
                return ANVIL_PASS_RUN_ERROR;
            }
            if (merged) {
                any_changed = true;
                changed = true;
            }
        }
        round_loops_destroy(&side_loops);

        /* Two-way branches over empty sides become selects. */
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            bool folded;
            if (!fold_two_way_branch(func, block, &folded)) {
                block_index_destroy(&index);
                return ANVIL_PASS_RUN_ERROR;
            }
            if (folded) {
                any_changed = true;
                changed = true;
                break; /* Pred caches and block iteration are now stale. */
            }
        }

        if (any_changed) {
            block_index_destroy(&index);
            continue;
        }
        
        /* Remove empty blocks (blocks with just a branch), except a loop's
         * preheader whose edges would reach the header without one, and a
         * loop exit's block of PHI copies (anvil_opt_exit_copies_needed).
         * The loop analysis is built only when a block may be either: its
         * target has several predecessors, and it has not exactly one
         * predecessor ending in an unconditional branch (that predecessor
         * becomes the preheader).  A removal ends the sweep, so the
         * analysis never outlives a change. */
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t loops;
        bool analysed = false;
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            /* Don't remove entry block */
            if (block == func->entry) continue;
            
            if (is_empty_block(block)) {
                anvil_block_t *target = block->last->true_block;
                bool lone_entry = block->num_preds == 1 && block->preds[0]->last && block->preds[0]->last->op == ANVIL_OP_BR;
                if (target && target != block && count_preds(func, target) > 1 && !lone_entry && !analysed) {
                    if (!anvil_opt_cfg_build(func, &cfg)) {
                        block_index_destroy(&index);
                        return ANVIL_PASS_RUN_ERROR;
                    }
                    if (!anvil_loop_analysis_build(&cfg, &loops)) {
                        anvil_opt_cfg_destroy(&cfg);
                        block_index_destroy(&index);
                        return ANVIL_PASS_RUN_ERROR;
                    }
                    analysed = true;
                }
                bool kept = analysed && (anvil_opt_preheader_needed(&cfg, &loops, block) || anvil_opt_exit_copies_needed(&cfg, &loops, block));
                if (target && target != block && !kept) {
                    anvil_block_t **old_preds = NULL;
                    size_t num_old_preds = 0;
                    if (!copy_block_preds(block, &old_preds, &num_old_preds)) {
                        release_loops(&cfg, &loops, analysed);
                        block_index_destroy(&index);
                        return ANVIL_PASS_RUN_ERROR;
                    }

                    /* A predecessor reaching the target already gets a
                     * second edge to it: harmless unless the target's PHIs
                     * would need two values from it (a switch's cases
                     * sharing one destination keep their own edges). */
                    bool edge_collision = false;
                    bool target_phis = target->first && target->first->op == ANVIL_OP_PHI;
                    for (size_t i = 0; i < num_old_preds && target_phis; i++) {
                        if (anvil_opt_branches_to(old_preds[i], target)) {
                            edge_collision = true;
                            break;
                        }
                    }
                    if (edge_collision) {
                        free(old_preds);
                        continue;
                    }

                    /* Allocate and validate every PHI replacement before
                     * redirecting any edge or unlinking the empty block. */
                    if (!rewrite_phi_predecessor(target, block, old_preds,
                                                 num_old_preds)) {
                        free(old_preds);
                        release_loops(&cfg, &loops, analysed);
                        block_index_destroy(&index);
                        return ANVIL_PASS_RUN_ERROR;
                    }
                    replace_branch_target(func, block, target);
                    free(old_preds);
                    remove_block(func, block);
                    any_changed = true;
                    changed = true;
                    break; /* Pred caches and block iteration are now stale. */
                }
            }
        }
        release_loops(&cfg, &loops, analysed);

        if (any_changed) {
            block_index_destroy(&index);
            continue;
        }
        
        /* Try to merge blocks */
        for (anvil_block_t *block = func->blocks; block; block = block->next) {
            if (try_merge_blocks(func, block)) {
                any_changed = true;
                changed = true;
                break;  /* Restart iteration after modification */
            }
        }

        if (any_changed) {
            block_index_destroy(&index);
            continue;
        }
        
        /* Remove unreachable blocks */
        bool *reachable = anvil_ctx_calloc(ctx, index.count,
                                           sizeof(*reachable));
        anvil_block_t **worklist = anvil_ctx_malloc(
            ctx, index.count * sizeof(*worklist));
        if (!reachable || !worklist ||
            !mark_reachable_iterative(&index, func->entry,
                                      reachable, worklist)) {
            free(reachable);
            free(worklist);
            block_index_destroy(&index);
            return ANVIL_PASS_RUN_ERROR;
        }
            
        anvil_block_t *block = func->blocks;
        while (block) {
            anvil_block_t *next = block->next;
            size_t block_index;
            if (!block_index_find(&index, block, &block_index)) {
                anvil_set_error(ctx, ANVIL_ERR_INVALID_ARG,
                                "CFG block disappeared during reachability");
                free(reachable);
                free(worklist);
                block_index_destroy(&index);
                return ANVIL_PASS_RUN_ERROR;
            }
            if (!reachable[block_index] && block != func->entry) {
                (void)rewrite_successor_phis(block->last, block, NULL);
                remove_block(func, block);
                any_changed = true;
                changed = true;
            }
            block = next;
        }
        free(reachable);
        free(worklist);
        block_index_destroy(&index);
        
    } while (any_changed);
    
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    /* The canonical form loop passes start from: every loop entered from
     * outside has a preheader, kept above. */
    anvil_pass_result_t preheaders = anvil_opt_ensure_preheaders(func);
    if (preheaders == ANVIL_PASS_RUN_ERROR)
        return preheaders;
    return changed || preheaders == ANVIL_PASS_RUN_CHANGED ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

anvil_error_t anvil_func_remove_unreachable_blocks(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_ERR_INVALID_ARG;
    anvil_ctx_t *ctx = func->parent->ctx;
    if (func->is_declaration || !func->blocks || !func->entry)
        return ANVIL_OK;

    block_index_t index;
    if (!block_index_build(func, &index)) return ANVIL_ERR_NOMEM;
    bool *reachable = anvil_ctx_calloc(ctx, index.count, sizeof(*reachable));
    anvil_block_t **worklist = anvil_ctx_malloc(ctx,
                                                index.count * sizeof(*worklist));
    anvil_error_t status = ANVIL_OK;
    if (!reachable || !worklist ||
        !mark_reachable_iterative(&index, func->entry, reachable, worklist)) {
        status = anvil_ctx_get_last_error(ctx) != ANVIL_OK
            ? anvil_ctx_get_last_error(ctx) : ANVIL_ERR_NOMEM;
        goto done;
    }

    /* Detach PHI edges first, then unlink: a removed block never feeds a
     * kept PHI and reachable code never names a removed block. */
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        size_t slot;
        if (block_index_find(&index, block, &slot) && !reachable[slot] &&
            block->last)
            (void)rewrite_successor_phis(block->last, block, NULL);
    }
    for (anvil_block_t *block = func->blocks; block;) {
        anvil_block_t *next = block->next;
        size_t slot;
        if (block_index_find(&index, block, &slot) && !reachable[slot] &&
            block != func->entry)
            remove_block(func, block);
        block = next;
    }
    anvil_func_invalidate_cfg(func);

done:
    free(reachable);
    free(worklist);
    block_index_destroy(&index);
    return status;
}

anvil_pass_result_t anvil_pass_simplify_cfg(anvil_func_t *func)
{
    return simplify_cfg(func, RANGE_SOLVE_LIMIT);
}

bool anvil_opt_clean_cfg(anvil_func_t *func, bool *changed)
{
    anvil_pass_result_t result = simplify_cfg(func, 0);
    *changed = result == ANVIL_PASS_RUN_CHANGED;
    return result != ANVIL_PASS_RUN_ERROR;
}
