/*
 * ANVIL - Dead Store Elimination Pass
 *
 * Removes stores and block writes (copies, moves, fills of a constant size)
 * whose bytes nothing reads before later writes cover them on every path from
 * them, or, in a stack object, before the function returns.
 *
 * Example:
 *   *p = 1
 *   if (c) x = x + 1
 *   *p = 2
 * Becomes:
 *   if (c) x = x + 1
 *   *p = 2
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include <stdlib.h>

/* The stack objects one run asks anvil_memory_hidden about, each once; any
 * further one counts as seen from outside. */
#define HIDDEN_CACHE_LIMIT 64

/* A search's marks on a block: reached with the write's address values as
 * they were (SAME), or again after a block that may define them anew. */
enum { REACHED_SAME = 1, REACHED_AGAIN = 2 };

typedef struct {
    const anvil_instr_t *instr;
    const anvil_value_t *pointer;
    size_t size;
    const anvil_alias_class_t *alias_class;
    const anvil_value_t *stack; /* the stack object it writes into (anvil_memory_object), or NULL */
    size_t block;
    bool hidden;    /* only the function's own accesses reach the object (anvil_memory_hidden) */
    bool may_fault; /* its destination may fault: removed, the fault moves to the write that covers it */
} dead_write_t;

typedef struct {
    anvil_opt_cfg_t cfg;
    unsigned char *marks;
    size_t *pending; /* block * 2 + again */
    size_t *touched;
    size_t touched_count;
    size_t scanned;
    struct {
        const anvil_value_t *object;
        bool hidden;
    } hidden[HIDDEN_CACHE_LIMIT];
    size_t hidden_count;
} dead_store_t;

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

/* Whether a copy's or a move's source cannot fault (a fill reads none). */
static bool source_cannot_fault(const anvil_instr_t *instr)
{
    const anvil_value_t *source;
    size_t source_size;
    return !anvil_mem_op_reads_source(instr->op) ||
           (anvil_memory_block_range(instr, ANVIL_MEM_OPERAND_SRC, &source, &source_size) && source_size != ANVIL_MEMORY_SIZE_UNKNOWN &&
            anvil_memory_cannot_fault(source, source_size));
}

/* Whether none of the accesses of `instr`, a write of `size` bytes at `ptr` after one of `first_size` bytes at `first`,
 * can fault: its destination (anvil_memory_cannot_fault, or inside the bytes the first wrote), and a copy's or a
 * move's source. */
static bool write_cannot_fault(const anvil_instr_t *instr, const anvil_value_t *ptr, size_t size, const anvil_value_t *first, size_t first_size)
{
    return (anvil_memory_cannot_fault(ptr, size) || anvil_memory_covers(first, first_size, ptr, size)) && source_cannot_fault(instr);
}

/* Whether `instr` may read the bytes the write left: after a block that may define the write's address values anew
 * (`again`), any byte of its object.  Nothing reads a hidden object but through addresses based on it. */
static bool may_read(const anvil_instr_t *instr, const dead_write_t *write, bool again)
{
    const anvil_value_t *pointer = again ? write->stack : write->pointer;
    size_t size = again ? ANVIL_MEMORY_SIZE_UNKNOWN : write->size;
    if (instr->op == ANVIL_OP_CALL || anvil_op_is_atomic(instr->op))
        return !write->hidden && (instr->op != ANVIL_OP_CALL || anvil_opt_call_observes(instr, pointer));
    /* A masked load may read its whole vector. */
    if (instr->op == ANVIL_OP_MASKED_LOAD) {
        anvil_value_t *read;
        size_t read_size;
        bool writes;
        return !anvil_opt_access_range(instr, &read, &read_size, &writes) || anvil_memory_alias(pointer, size, read, read_size) != ANVIL_ALIAS_NO;
    }
    bool block = anvil_op_is_mem(instr->op);
    if (!block && (instr->op != ANVIL_OP_LOAD || !instr->result))
        return false;
    if (write->hidden && !anvil_memory_based_on(instr->operands[0], write->stack) &&
        (!block || !anvil_memory_based_on(instr->operands[ANVIL_MEM_OPERAND_SRC], write->stack)))
        return false;
    if (block)
        return anvil_memory_block_touches(instr, pointer, size, false);
    return anvil_memory_alias_class(pointer, size, write->alias_class, instr->operands[0], instr->result->type->size,
                                    instr->memory_access.alias_class) != ANVIL_ALIAS_NO;
}

/* Whether `instr` writes every byte the write did, without a fault a handler could see before it. */
static bool covers_write(const anvil_instr_t *instr, const dead_write_t *write)
{
    const anvil_value_t *later;
    size_t later_size;
    return written_range(instr, &later, &later_size) && anvil_memory_covers(later, later_size, write->pointer, write->size) &&
           write_cannot_fault(instr, later, later_size, write->pointer, write->size);
}

typedef enum { SCAN_FAILED, SCAN_COVERED, SCAN_CONTINUES } scan_t;

/* Reads the block's instructions from `instr` on: whether one may read the write's bytes or show them to a handler
 * first (failed), a later write covers them (covered), or the block's end continues the path. */
static scan_t scan(dead_store_t *pass, const anvil_instr_t *instr, const dead_write_t *write, bool again)
{
    for (; instr; instr = instr->next) {
        if (instr->op == ANVIL_OP_PHI)
            continue;
        if (++pass->scanned > ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS || may_read(instr, write, again))
            return SCAN_FAILED;
        if (!again && covers_write(instr, write))
            return SCAN_COVERED;
        /* A write that may fault moves its fault to the one that covers it: nothing between may leave or change
         * memory a handler sees.  Else a handler, or a caller an unwind reaches, sees the write unless the object is
         * hidden from both. */
        if (write->may_fault ? anvil_opt_may_leave(instr) || anvil_opt_may_change_memory(instr) : !write->hidden && anvil_opt_may_leave(instr))
            return SCAN_FAILED;
        if (anvil_op_has(instr->op, ANVIL_OPF_TERMINATOR))
            return SCAN_CONTINUES;
    }
    return SCAN_FAILED;
}

/* Queues `block` for the search unless a visit at least as strict is done or queued: false past the search's budget. */
static bool reach(dead_store_t *pass, size_t block, bool again, size_t *count)
{
    unsigned char mark = again ? REACHED_AGAIN : REACHED_SAME;
    if (pass->marks[block] & (mark | REACHED_AGAIN))
        return true;
    if (!pass->marks[block]) {
        if (pass->touched_count == ANVIL_OPT_PATH_SEARCH_BLOCKS)
            return false;
        pass->touched[pass->touched_count++] = block;
    }
    pass->marks[block] |= mark;
    pass->pending[(*count)++] = block * 2 + again;
    return true;
}

/* Whether every path from the write reaches a write that covers its bytes, or the function's return from a stack
 * object, before anything may read them.  A path that goes around a cycle (an edge to a block no later in reverse
 * postorder, which every cycle has, and every path back to a block where the write's address values may be defined
 * anew) goes on, in a stack object only, as a write of all of it that nothing covers; elsewhere a cycle may never
 * end, and the write would stay visible. */
static bool dead_on_every_path(dead_store_t *pass, const dead_write_t *write)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t count = 0;
    bool dead = true;
    pass->scanned = 0;
    pass->touched_count = 0;
    pass->pending[count++] = write->block * 2;
    for (bool first = true; dead && count; first = false) {
        size_t entry = pass->pending[--count], block = entry / 2;
        bool again = entry % 2;
        scan_t outcome = scan(pass, first ? write->instr->next : cfg->blocks[block]->first, write, again);
        if (outcome == SCAN_COVERED)
            continue;
        bool returns = cfg->blocks[block]->last->op == ANVIL_OP_RET;
        bool ends = cfg->successor_offsets[block] == cfg->successor_offsets[block + 1];
        dead = outcome == SCAN_CONTINUES && (!ends || (returns && write->stack && !write->may_fault));
        for (size_t edge = cfg->successor_offsets[block]; dead && edge < cfg->successor_offsets[block + 1]; edge++) {
            size_t next = cfg->successors[edge];
            bool around = again || cfg->rpo_rank[next] <= cfg->rpo_rank[block];
            dead = (!around || (write->stack && !write->may_fault)) && reach(pass, next, around, &count);
        }
    }
    for (size_t index = 0; index < pass->touched_count; index++)
        pass->marks[pass->touched[index]] = 0;
    return dead;
}

/* Whether only the function's own accesses reach the stack object (anvil_memory_hidden), remembered for the run. */
static bool hidden_object(dead_store_t *pass, const anvil_value_t *object)
{
    for (size_t index = 0; index < pass->hidden_count; index++) {
        if (pass->hidden[index].object == object)
            return pass->hidden[index].hidden;
    }
    if (pass->hidden_count == HIDDEN_CACHE_LIMIT)
        return false;
    pass->hidden[pass->hidden_count].object = object;
    pass->hidden[pass->hidden_count].hidden = anvil_memory_hidden(object);
    return pass->hidden[pass->hidden_count++].hidden;
}

static bool is_dead_write(dead_store_t *pass, const anvil_instr_t *instr, size_t block)
{
    dead_write_t write = { .instr = instr, .alias_class = instr->memory_access.alias_class, .block = block };
    /* A copy whose source may fault keeps its read: no later write gives that fault. */
    if (!written_range(instr, &write.pointer, &write.size) || !source_cannot_fault(instr))
        return false;
    const anvil_value_t *object = anvil_memory_object(write.pointer);
    if (object && object->kind == ANVIL_VAL_INSTR && object->data.instr->op == ANVIL_OP_ALLOCA) {
        write.stack = object;
        write.hidden = hidden_object(pass, object);
    }
    write.may_fault = !anvil_memory_cannot_fault(write.pointer, write.size);
    return dead_on_every_path(pass, &write);
}

anvil_pass_result_t anvil_pass_dead_store(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks)
        return ANVIL_PASS_RUN_UNCHANGED;

    dead_store_t *pass = anvil_ctx_calloc(ctx, 1, sizeof(*pass));
    if (!pass)
        return ANVIL_PASS_RUN_ERROR;
    if (!anvil_opt_cfg_build(func, &pass->cfg)) {
        free(pass);
        return ANVIL_PASS_RUN_ERROR;
    }
    size_t count = pass->cfg.count;
    pass->marks = anvil_ctx_calloc(ctx, count, sizeof(*pass->marks));
    pass->pending = anvil_ctx_calloc(ctx, 2 * count + 1, sizeof(*pass->pending));
    pass->touched = anvil_ctx_calloc(ctx, count, sizeof(*pass->touched));
    bool ok = pass->marks && pass->pending && pass->touched;
    bool changed = false;
    /* Later writes first: a copy found dead no longer reads the writes before it. */
    for (size_t rank = pass->cfg.reachable_count; ok && rank-- > 0;) {
        size_t block = pass->cfg.rpo[rank];
        for (anvil_instr_t *instr = pass->cfg.blocks[block]->last, *next; instr; instr = next) {
            next = instr->prev;
            if ((instr->op == ANVIL_OP_STORE || anvil_mem_op_writes(instr->op)) && is_dead_write(pass, instr, block)) {
                anvil_opt_erase_instr(instr);
                changed = true;
            }
        }
    }
    free(pass->marks);
    free(pass->pending);
    free(pass->touched);
    anvil_opt_cfg_destroy(&pass->cfg);
    free(pass);

    if (!ok || anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
