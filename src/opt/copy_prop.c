/*
 * ANVIL - Copy Propagation Pass
 * 
 * Replaces uses of copied values with the original value.
 * This eliminates unnecessary copy operations and enables
 * further optimizations.
 * 
 * Example:
 *   y = x
 *   z = y + 1
 * Becomes:
 *   y = x
 *   z = x + 1
 * 
 * The dead copy (y = x) can then be removed by DCE.
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include <stdlib.h>
#include <string.h>

/* An integer operation by its right identity (anvil_opt_right_identity):
 * x + 0, x - 0, x * 1, x & -1, x << 0 and the like, a copy of x. */
static bool is_copy_instr(const anvil_instr_t *instr)
{
    int64_t identity;
    return instr && instr->result && instr->num_operands == 2 && anvil_opt_right_identity(instr->op, &identity) &&
           anvil_opt_is_identity_constant(instr->operands[1], identity);
}

/* Get the source value of a copy instruction: also a PHI that takes one
 * value (around a loop, or the same from every predecessor). */
static anvil_value_t *get_copy_source(anvil_instr_t *instr)
{
    if (instr->op == ANVIL_OP_PHI && instr->result)
        return instr->parent && instr->parent->parent && instr->parent == instr->parent->parent->entry ? NULL : anvil_opt_phi_single_value(instr);
    if (!is_copy_instr(instr)) return NULL;
    return instr->operands[0];
}

/* Main copy propagation pass */
anvil_pass_result_t anvil_pass_copy_prop(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks) return ANVIL_PASS_RUN_UNCHANGED;
    
    bool changed = false;
    
    /* Iterate through all instructions looking for copies */
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            anvil_value_t *src = get_copy_source(instr);
            anvil_value_t *dst = instr->result;
            
            if (!src || !dst) continue;
            if (src == dst) continue;  /* Self-copy, skip */
            
            /* Replace all uses of dst with src */
            int replaced = anvil_opt_replace_uses_in_func(func, dst, src);
            if (replaced > 0) {
                changed = true;
            }
        }
    }
    
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
