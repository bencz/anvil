/*
 * ANVIL - Dead Store Elimination Pass
 * 
 * Removes stores and block writes (copies, moves, fills of a constant size)
 * that are overwritten before being read.
 * 
 * Example:
 *   *p = 1
 *   *p = 2
 * Becomes:
 *   *p = 2
 * 
 * The first store is dead because its value is never read.
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include <stdlib.h>
#include <string.h>

#define same_pointer anvil_opt_same_pointer

/* Check if an instruction may observe the value written by a store.
 *
 * Without alias analysis, a load through a different SSA pointer is not proof
 * that the locations are disjoint: function parameters, GEPs and bitcasts may
 * still alias.  A later overwrite may kill the store only after every
 * intervening potential read has been ruled out, so conservatively treat every
 * load as a read barrier, and a call that may read the stored memory
 * (anvil_opt_call_observes). */
static bool may_read_memory(anvil_instr_t *instr, const anvil_value_t *ptr)
{
    if (!instr) return false;
    if (anvil_op_is_atomic(instr->op))
        return true;

    if (instr->op == ANVIL_OP_CALL)
        return anvil_opt_call_observes(instr, ptr);
    if (anvil_op_is_mem(instr->op))
        return anvil_memory_block_touches(instr, ptr, 0, false);

    return instr->op == ANVIL_OP_LOAD || instr->op == ANVIL_OP_MASKED_LOAD;
}

static bool may_exit_before_overwrite(const anvil_instr_t *instr)
{
    switch (instr->op)
    {
        case ANVIL_OP_SDIV:
        case ANVIL_OP_UDIV:
        case ANVIL_OP_SMOD:
        case ANVIL_OP_UMOD:
        case ANVIL_OP_STORE:
        case ANVIL_OP_MEM_COPY:
        case ANVIL_OP_MEM_MOVE:
        case ANVIL_OP_MEM_FILL:
        case ANVIL_OP_MEM_COMPARE:
        case ANVIL_OP_MASKED_STORE:
        case ANVIL_OP_ALLOCA:
        case ANVIL_OP_FADD:
        case ANVIL_OP_FSUB:
        case ANVIL_OP_FMUL:
        case ANVIL_OP_FDIV:
        case ANVIL_OP_FCMP:
        case ANVIL_OP_FPTRUNC:
        case ANVIL_OP_FPEXT:
        case ANVIL_OP_FPTOSI:
        case ANVIL_OP_FPTOUI:
        case ANVIL_OP_SITOFP:
        case ANVIL_OP_UITOFP:
            return true;
        default:
            return false;
    }
}

/* The bytes `instr` writes, when they are known: a store's, a block
 * operation's of a constant size; neither volatile. */
static bool written_range(const anvil_instr_t *instr, const anvil_value_t **ptr, size_t *size)
{
    if (instr->memory_access.is_volatile)
        return false;
    if (instr->op == ANVIL_OP_STORE && instr->num_operands == 2) {
        *ptr = instr->operands[1];
        *size = instr->operands[0]->type->size;
        return true;
    }
    return anvil_mem_op_writes(instr->op) && anvil_memory_block_range(instr, ANVIL_MEM_OPERAND_DST, ptr, size) && *size != ANVIL_MEMORY_SIZE_UNKNOWN;
}

/* Whether none of the accesses of `instr`, a write of `size` bytes at `ptr` after one of `first_size` bytes at `first`,
 * can fault: its destination (anvil_memory_cannot_fault, or inside the bytes the first wrote), and a copy's or a
 * move's source. */
static bool write_cannot_fault(const anvil_instr_t *instr, const anvil_value_t *ptr, size_t size, const anvil_value_t *first, size_t first_size)
{
    const anvil_value_t *source;
    size_t source_size;
    if (!anvil_memory_cannot_fault(ptr, size) && !anvil_memory_covers(first, first_size, ptr, size))
        return false;
    return !anvil_mem_op_reads_source(instr->op) ||
           (anvil_memory_block_range(instr, ANVIL_MEM_OPERAND_SRC, &source, &source_size) && source_size != ANVIL_MEMORY_SIZE_UNKNOWN &&
            anvil_memory_cannot_fault(source, source_size));
}

/* Whether a store or a block write is overwritten before anything reads it, within its block. */
static bool is_dead_write(anvil_instr_t *write)
{
    const anvil_value_t *ptr;
    size_t size;
    if (!written_range(write, &ptr, &size))
        return false;

    for (anvil_instr_t *instr = write->next; instr; instr = instr->next) {
        if (instr->memory_access.is_volatile)
            return false;

        /* Any potentially aliasing read observes the first write. */
        if (may_read_memory(instr, ptr)) {
            return false;
        }

        /* A later write of the same bytes or more kills the first when none of its accesses can fault: else a handler
         * reached by its fault before it writes (a wider write reaching an unmapped page, a copy reading its source
         * first) would see the first write. */
        const anvil_value_t *later;
        size_t later_size;
        if (written_range(instr, &later, &later_size) &&
            ((instr->op == ANVIL_OP_STORE && write->op == ANVIL_OP_STORE && same_pointer(later, ptr)) ||
             (anvil_memory_covers(later, later_size, ptr, size) && write_cannot_fault(instr, later, later_size, ptr, size))))
            return true;

        /* A handler reached before the overwrite may observe the first write. */
        if (may_exit_before_overwrite(instr))
            return false;

        /* If we hit a branch, stop (cross-block analysis not done here) */
        if (anvil_op_has(instr->op, ANVIL_OPF_TERMINATOR))
            return false;
    }

    return false;
}

/* Main dead store elimination pass */
anvil_pass_result_t anvil_pass_dead_store(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks) return ANVIL_PASS_RUN_UNCHANGED;
    
    bool changed = false;
    
    /* Iterate through all blocks */
    for (anvil_block_t *block = func->blocks; block; block = block->next) {
        anvil_instr_t *instr = block->first;
        
        while (instr) {
            anvil_instr_t *next = instr->next;
            
            if ((instr->op == ANVIL_OP_STORE || anvil_mem_op_writes(instr->op)) && is_dead_write(instr)) {
                anvil_opt_erase_instr(instr);
                changed = true;
            }
            
            instr = next;
        }
    }
    
    if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
