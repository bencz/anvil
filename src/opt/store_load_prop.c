/*
 * ANVIL - Store-Load Propagation Pass
 * 
 * Replaces a load that immediately follows a store it reads with the
 * stored value, or the part of it the load covers (anvil_opt_forward_plan).
 *
 * Example:
 *   store %val, %addr
 *   %x = load %addr
 * Becomes:
 *   store %val, %addr
 *   ; load eliminated, uses of %x replaced with %val
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include <stdlib.h>
#include <string.h>

/* A load right after a store it reads (anvil_opt_forward_plan) takes the
 * stored value; false when it does not, or when an allocation fails
 * (*failed). */
static bool opt_store_load_propagate(anvil_ctx_t *ctx, anvil_instr_t *store, anvil_instr_t *load, bool *failed)
{
    if (store->op != ANVIL_OP_STORE || load->op != ANVIL_OP_LOAD || load->memory_access.is_volatile || load->num_operands != 1 || !load->result)
        return false;

    anvil_opt_forward_t plan;
    if (!anvil_opt_forward_plan(ctx, store, load->operands[0], load->result->type, &plan))
        return false;
    anvil_instr_t *steps[ANVIL_OPT_FORWARD_STEPS];
    size_t count = 0;
    anvil_value_t *value = anvil_opt_forward_build(ctx, &plan, steps, &count);
    if (!value) {
        *failed = true;
        return false;
    }
    for (size_t step = 0; step < count; step++)
        anvil_opt_insert_before(load, steps[step]);
    anvil_opt_replace_uses_in_func(load->parent->parent, load->result, value);
    anvil_opt_erase_instr(load);
    return true;
}

/* Main store-load propagation pass.
 * The pass manager runs a global fixpoint across all passes, so we only do one
 * sweep here. */
anvil_pass_result_t anvil_pass_store_load_prop(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks) return ANVIL_PASS_RUN_UNCHANGED;

    bool changed = false;
    bool failed = false;

    for (anvil_block_t *block = func->blocks; block && !failed; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr && !failed; instr = instr->next) {
            if (instr->op == ANVIL_OP_NOP) continue;
            if (instr->op != ANVIL_OP_STORE) continue;

            /* Find next non-NOP instruction */
            anvil_instr_t *next = instr->next;
            while (next && next->op == ANVIL_OP_NOP) next = next->next;

            if (next && opt_store_load_propagate(ctx, instr, next, &failed)) {
                changed = true;
            }
        }
    }

    if (failed || anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
