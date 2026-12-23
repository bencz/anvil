/*
 * ANVIL - Redundant Load Elimination Pass
 *
 * A load takes the value an earlier access left at its address
 * (anvil_opt_forward_plan):
 *   - an access earlier in its block or in a dominating one, every path
 *     between them preserving the memory (find_available);
 *   - at a join, the values the predecessors leave there, merged by PHIs
 *     (merge_at_join); when one predecessor leaves none, a load at the end
 *     of that predecessor provides it (partial redundancy elimination).
 *     The merge is made only when it runs fewer instructions than the load
 *     it removes (merge_pays).
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "anvil/anvil_analysis.h"
#include <stdlib.h>
#include <string.h>

/* The values at block starts one run remembers. */
#define REMEMBERED_LIMIT 64

/* An integer whose bits fill its bytes, at most 64 of them. */
static bool byte_integer(anvil_type_t *type)
{
    return anvil_type_is_integer(type) && type->size && type->size <= sizeof(uint64_t) && anvil_type_bit_width(type) == type->size * 8;
}

bool anvil_opt_forward_plan(anvil_ctx_t *ctx, const anvil_instr_t *access, const anvil_value_t *address, anvil_type_t *type, anvil_opt_forward_t *plan)
{
    anvil_value_t *value;
    const anvil_value_t *at;
    if (access->memory_access.is_volatile || !type)
        return false;
    if (access->op == ANVIL_OP_LOAD && access->num_operands == 1 && access->result) {
        value = access->result;
        at = access->operands[0];
    } else if (access->op == ANVIL_OP_STORE && access->num_operands == 2) {
        value = access->operands[0];
        at = access->operands[1];
    } else if (access->op == ANVIL_OP_MEM_FILL) {
        /* A fill of a constant byte gives an integer load it covers that
         * byte in each of its bytes. */
        const anvil_value_t *start;
        size_t size;
        if (!anvil_opt_is_const_int(access->operands[1]) || !byte_integer(type) || !anvil_memory_block_range(access, ANVIL_MEM_OPERAND_DST, &start, &size) ||
            !anvil_memory_covers(start, size, address, type->size))
            return false;
        *plan = (anvil_opt_forward_t){ .value = access->operands[1], .type = type, .shift = 0, .replicate = true };
        return true;
    } else {
        return false;
    }
    size_t offset;
    if (!value->type || !anvil_memory_within(at, value->type->size, address, type->size, &offset))
        return false;
    *plan = (anvil_opt_forward_t){ .value = value, .type = type, .shift = 0, .replicate = false };
    if (!offset && anvil_types_equal(value->type, type))
        return true;
    const anvil_arch_info_t *architecture = anvil_ctx_get_arch_info(ctx);
    if (!architecture || !byte_integer(value->type) || !byte_integer(type))
        return false;
    size_t below = architecture->endian == ANVIL_ENDIAN_BIG ? value->type->size - offset - type->size : offset;
    plan->shift = (unsigned)(below * 8);
    return true;
}

anvil_value_t *anvil_opt_forward_build(anvil_ctx_t *ctx, const anvil_opt_forward_t *plan, anvil_instr_t **steps, size_t *count)
{
    *count = 0;
    anvil_value_t *value = plan->value;
    if (plan->replicate)
        return anvil_opt_make_const_int(ctx, plan->type, (int64_t)anvil_opt_replicated_byte((uint8_t)value->data.u, (unsigned)plan->type->size));
    anvil_type_t *source = value->type;
    if (!plan->shift && anvil_types_equal(source, plan->type))
        return value;
    if (value->kind == ANVIL_VAL_CONST_INT) {
        uint64_t bits = (value->data.u & anvil_opt_width_mask(anvil_type_bit_width(source))) >> plan->shift;
        return anvil_opt_make_const_int(ctx, plan->type, (int64_t)bits);
    }
    anvil_instr_t *shifted = NULL;
    if (plan->shift) {
        shifted = anvil_opt_make_binary(ctx, ANVIL_OP_SHR, source, value, anvil_opt_make_const_int(ctx, source, plan->shift), "forward.part");
        if (!shifted)
            return NULL;
        value = shifted->result;
    }
    anvil_op_t op = source->size > plan->type->size ? ANVIL_OP_TRUNC : ANVIL_OP_BITCAST;
    anvil_instr_t *cast = anvil_opt_make_instr(ctx, op, plan->type, value, NULL, "forward.value");
    if (!cast)
        return NULL;
    if (shifted)
        steps[(*count)++] = shifted;
    steps[(*count)++] = cast;
    return cast->result;
}

/* Whether `instr` may change the memory `load` reads. */
static bool may_modify(const anvil_instr_t *instr, const anvil_instr_t *load)
{
    anvil_value_t *ptr = load->operands[0];
    if (!instr || anvil_memory_read_only(ptr)) return false;
    if (anvil_op_is_atomic(instr->op))
        return true;

    if (instr->op == ANVIL_OP_STORE && instr->num_operands > 1)
        return anvil_memory_alias_class(instr->operands[1], instr->operands[0]->type->size, instr->memory_access.alias_class, ptr,
                                        load->result->type->size, load->memory_access.alias_class) != ANVIL_ALIAS_NO;
    /* A masked store may write its whole vector. */
    if (instr->op == ANVIL_OP_MASKED_STORE) {
        anvil_value_t *written;
        size_t written_size;
        bool write;
        return !anvil_opt_access_range(instr, &written, &written_size, &write) ||
               anvil_memory_alias(written, written_size, ptr, load->result->type->size) != ANVIL_ALIAS_NO;
    }

    if (anvil_op_is_mem(instr->op))
        return anvil_memory_block_touches(instr, ptr, load->result->type->size, true);

    /* An observable call may synchronize with what changes any memory. */
    if (instr->op == ANVIL_OP_CALL)
        return (anvil_opt_call_effects(instr) & ANVIL_EFFECT_OBSERVABLE) || anvil_memory_call_touches(instr, ptr, true);

    return false;
}

typedef enum {
    BLOCK_UNSEEN,
    BLOCK_DEFINES,     /* an access in it leaves the value at its end */
    BLOCK_CLOBBERS,    /* the value at its end is unknown */
    BLOCK_TRANSPARENT, /* it leaves memory there as it entered */
} block_state_t;

/* What a join search knows of a block of the CFG. */
typedef struct {
    unsigned char state;
    bool available; /* every path to its end ends in an access giving the value */
    bool needed;    /* the merged value flows through its end */
    anvil_instr_t *access;
    anvil_opt_forward_t plan;
    anvil_value_t *value; /* BLOCK_DEFINES: the value at its end, once built */
    anvil_instr_t *phi;   /* the merging PHI of a needed join */
} block_fact_t;

/* The value at a block's start the run found for a load of `type` at
 * `address`: a later load finds it there. */
typedef struct {
    const anvil_block_t *block;
    const anvil_value_t *address;
    const anvil_type_t *type;
    anvil_value_t *value;
} remembered_t;

typedef struct {
    anvil_instr_t *phi;
    size_t block;
    anvil_value_t *replacement; /* the one value it takes, or NULL */
} merge_phi_t;

typedef struct {
    anvil_ctx_t *ctx;
    anvil_func_t *func;
    anvil_opt_cfg_t cfg;
    bool *visited;
    bool *reached; /* read_from's marks, clear between its calls */
    size_t *worklist;
    block_fact_t *facts;
    bool *first_edges; /* per predecessor edge (count_predecessors) */
    size_t *distinct;  /* per block: its distinct predecessors */
    size_t seen[ANVIL_OPT_PATH_SEARCH_BLOCKS];
    size_t seen_count;
    size_t scanned; /* instructions the search read (ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS) */
    /* One PHI per searched block and the load's own. */
    merge_phi_t phis[ANVIL_OPT_PATH_SEARCH_BLOCKS + 1];
    size_t phi_count;
    /* Forwarding steps, each linked before its position (the instruction
     * after the access it reads). */
    anvil_instr_t *steps[ANVIL_OPT_PATH_SEARCH_BLOCKS * ANVIL_OPT_FORWARD_STEPS];
    anvil_instr_t *step_position[ANVIL_OPT_PATH_SEARCH_BLOCKS * ANVIL_OPT_FORWARD_STEPS];
    size_t step_count;
    remembered_t remembered[REMEMBERED_LIMIT];
    size_t remembered_count;
} load_elim_t;

/* Check every incoming path between a dominating access and this load. A loop
 * is visited once; its writes still invalidate availability even when the
 * header itself contains no store. */
static bool paths_preserve_value(anvil_instr_t *load, anvil_instr_t *candidate, const anvil_opt_cfg_t *cfg, bool *visited, size_t *worklist)
{
    memset(visited, 0, cfg->count * sizeof(*visited));
    size_t original = anvil_opt_cfg_index(cfg, load->parent);
    size_t count = 1;
    worklist[0] = original;
    bool first = true;

    while (count)
    {
        size_t block = worklist[--count];
        /* A backedge may revisit the load's block. On that visit its suffix
         * must also be checked: a store after the load affects the next trip. */
        anvil_instr_t *cursor = first ? load->prev : cfg->blocks[block]->last;
        first = false;
        for (; cursor && cursor != candidate; cursor = cursor->prev)
        {
            if (cursor->memory_access.is_volatile || may_modify(cursor, load))
                return false;
        }
        if (cursor == candidate)
            continue;

        for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++)
        {
            size_t predecessor = cfg->predecessors[edge];
            if (!visited[predecessor] && cfg->rpo_rank[predecessor] != SIZE_MAX)
            {
                visited[predecessor] = true;
                worklist[count++] = predecessor;
            }
        }
    }

    return true;
}

/* An access in the load's block before it, or in a dominating block, whose
 * value the load reads (*plan). */
static anvil_instr_t *find_available(load_elim_t *pass, anvil_instr_t *load, anvil_opt_forward_t *plan)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t block = anvil_opt_cfg_index(cfg, load->parent);
    anvil_value_t *pointer = load->operands[0];
    anvil_instr_t *cursor = load->prev;
    for (;;)
    {
        for (anvil_instr_t *instr = cursor; instr; instr = instr->prev)
        {
            if (instr->memory_access.is_volatile)
                return NULL;
            if (anvil_opt_forward_plan(pass->ctx, instr, pointer, load->result->type, plan))
                return paths_preserve_value(load, instr, cfg, pass->visited, pass->worklist) ? instr : NULL;
            if (may_modify(instr, load))
                return NULL;
        }

        size_t parent = cfg->idom[block];
        if (parent == SIZE_MAX || parent == block)
            return NULL;

        block = parent;
        cursor = cfg->blocks[block]->last;
    }
}

/* Scans back from `from` for what the memory the load reads holds there.
 * The address's own definition ends the scan: above it the address holds
 * another value, or none.  Past the search's budget the memory counts as
 * changed. */
static block_state_t scan_back(load_elim_t *pass, anvil_instr_t *from, const anvil_instr_t *load, block_fact_t *fact)
{
    anvil_value_t *address = load->operands[0];
    const anvil_instr_t *origin = address->kind == ANVIL_VAL_INSTR ? address->data.instr : NULL;
    for (anvil_instr_t *cursor = from; cursor; cursor = cursor->prev) {
        if (cursor == origin || cursor->memory_access.is_volatile || ++pass->scanned > ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS)
            return BLOCK_CLOBBERS;
        if (anvil_opt_forward_plan(pass->ctx, cursor, address, load->result->type, &fact->plan)) {
            fact->access = cursor;
            return BLOCK_DEFINES;
        }
        if (may_modify(cursor, load))
            return BLOCK_CLOBBERS;
    }
    return BLOCK_TRANSPARENT;
}

static anvil_value_t *remembered_value(const load_elim_t *pass, const anvil_block_t *block, const anvil_instr_t *load)
{
    for (size_t item = 0; item < pass->remembered_count; item++) {
        const remembered_t *entry = &pass->remembered[item];
        if (entry->block == block && entry->address == load->operands[0] && anvil_types_equal(entry->type, load->result->type))
            return entry->value;
    }
    return NULL;
}

/* Marks each edge that is the first into its block from its predecessor
 * (a PHI takes one value per predecessor) and counts each block's
 * predecessors, once per run; `marks` holds a value per block. */
static void count_predecessors(load_elim_t *pass, size_t *marks)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    for (size_t block = 0; block < cfg->count; block++)
        marks[block] = SIZE_MAX;
    for (size_t block = 0; block < cfg->count; block++) {
        for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++) {
            size_t predecessor = cfg->predecessors[edge];
            pass->first_edges[edge] = marks[predecessor] != block;
            marks[predecessor] = block;
            pass->distinct[block] += pass->first_edges[edge];
        }
    }
}

static size_t single_predecessor(const anvil_opt_cfg_t *cfg, size_t block)
{
    return cfg->predecessors[cfg->predecessor_offsets[block]];
}

static bool predecessors_reachable(const anvil_opt_cfg_t *cfg, size_t block)
{
    for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++)
        if (cfg->rpo_rank[cfg->predecessors[edge]] == SIZE_MAX)
            return false;
    return true;
}

/* Records the blocks backward from the predecessors of the load's block,
 * through blocks that leave the memory as it entered; false when the search
 * grows past its limit.  A block the load's block dominates closes a cycle
 * through the load: what a loop carries back to its own load is LICM's
 * scalar promotion, which also gives the loop's exit values and closed
 * forms, so the search ends there. */
static bool explore(load_elim_t *pass, anvil_instr_t *load, size_t origin)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t count = 0;
    for (size_t edge = cfg->predecessor_offsets[origin]; edge < cfg->predecessor_offsets[origin + 1]; edge++)
        pass->worklist[count++] = cfg->predecessors[edge];
    while (count) {
        size_t block = pass->worklist[--count];
        block_fact_t *fact = &pass->facts[block];
        if (fact->state != BLOCK_UNSEEN)
            continue;
        if (pass->seen_count == ANVIL_OPT_PATH_SEARCH_BLOCKS)
            return false;
        pass->seen[pass->seen_count++] = block;
        if (anvil_opt_cfg_dominates(cfg, origin, block)) {
            fact->state = BLOCK_CLOBBERS;
            continue;
        }
        fact->state = (unsigned char)scan_back(pass, cfg->blocks[block]->last, load, fact);
        if (fact->state != BLOCK_TRANSPARENT)
            continue;
        if ((fact->value = remembered_value(pass, cfg->blocks[block], load))) {
            fact->state = BLOCK_DEFINES;
            continue;
        }
        if (block == cfg->entry || !predecessors_reachable(cfg, block)) {
            fact->state = BLOCK_CLOBBERS;
            continue;
        }
        for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++)
            if (pass->facts[cfg->predecessors[edge]].state == BLOCK_UNSEEN)
                pass->worklist[count++] = cfg->predecessors[edge];
    }
    return true;
}

/* Availability: the largest set of blocks where every path ends in an
 * access giving the value (a cycle of transparent blocks keeps it). */
static void solve_availability(load_elim_t *pass)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    for (size_t item = 0; item < pass->seen_count; item++) {
        block_fact_t *fact = &pass->facts[pass->seen[item]];
        fact->available = fact->state != BLOCK_CLOBBERS;
    }
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t item = 0; item < pass->seen_count; item++) {
            size_t block = pass->seen[item];
            block_fact_t *fact = &pass->facts[block];
            if (fact->state != BLOCK_TRANSPARENT || !fact->available)
                continue;
            for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++) {
                if (!pass->facts[cfg->predecessors[edge]].available) {
                    fact->available = false;
                    changed = true;
                    break;
                }
            }
        }
    }
}

/* Marks the blocks the merged value flows through, back from `block`. */
static void mark_needed(load_elim_t *pass, size_t block)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t count = 0;
    pass->worklist[count++] = block;
    while (count) {
        size_t current = pass->worklist[--count];
        block_fact_t *fact = &pass->facts[current];
        if (fact->needed)
            continue;
        fact->needed = true;
        if (fact->state != BLOCK_TRANSPARENT)
            continue;
        for (size_t edge = cfg->predecessor_offsets[current]; edge < cfg->predecessor_offsets[current + 1]; edge++)
            if (!pass->facts[cfg->predecessors[edge]].needed)
                pass->worklist[count++] = cfg->predecessors[edge];
    }
}

/* The value at the end of a needed block. */
static anvil_value_t *value_at_end(const load_elim_t *pass, size_t block)
{
    while (pass->facts[block].state == BLOCK_TRANSPARENT && !pass->facts[block].phi)
        block = single_predecessor(&pass->cfg, block);
    const block_fact_t *fact = &pass->facts[block];
    return fact->state == BLOCK_DEFINES ? fact->value : fact->phi->result;
}

static anvil_value_t *resolve(const load_elim_t *pass, anvil_value_t *value)
{
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t item = 0; item < pass->phi_count; item++) {
            if (pass->phis[item].replacement && pass->phis[item].phi->result == value) {
                value = pass->phis[item].replacement;
                changed = true;
            }
        }
    }
    return value;
}

static size_t merge_index(const load_elim_t *pass, const anvil_value_t *value)
{
    for (size_t item = 0; item < pass->phi_count; item++)
        if (pass->phis[item].phi->result == value)
            return item;
    return SIZE_MAX;
}

/* Drops the PHIs that merge one value, before any is linked: PHIs that take
 * only each other and one value besides (a PHI and itself, or joins on a
 * cycle) are all that value. */
static void drop_single_value_phis(load_elim_t *pass)
{
    for (size_t item = 0; item < pass->phi_count; item++) {
        if (pass->phis[item].replacement)
            continue;
        bool grouped[ANVIL_OPT_PATH_SEARCH_BLOCKS + 1] = { false };
        size_t group[ANVIL_OPT_PATH_SEARCH_BLOCKS + 1], count = 0;
        anvil_value_t *single = NULL;
        bool several = false;
        group[count++] = item;
        grouped[item] = true;
        for (size_t at = 0; at < count && !several; at++) {
            anvil_instr_t *phi = pass->phis[group[at]].phi;
            for (size_t operand = 0; operand < phi->num_operands && !several; operand++) {
                anvil_value_t *value = phi->operands[operand] = resolve(pass, phi->operands[operand]);
                size_t other = merge_index(pass, value);
                if (other != SIZE_MAX) {
                    if (!grouped[other]) {
                        grouped[other] = true;
                        group[count++] = other;
                    }
                } else if (single && single != value) {
                    several = true;
                } else {
                    single = value;
                }
            }
        }
        for (size_t at = 0; single && !several && at < count; at++)
            pass->phis[group[at]].replacement = single;
    }
    /* A PHI kept earlier may take one dropped later. */
    for (size_t item = 0; item < pass->phi_count; item++) {
        anvil_instr_t *phi = pass->phis[item].phi;
        for (size_t operand = 0; !pass->phis[item].replacement && operand < phi->num_operands; operand++)
            phi->operands[operand] = resolve(pass, phi->operands[operand]);
    }
}

/* Where a value is defined once the merge is linked: its block (the entry
 * for a parameter) and the instruction after the definition there. */
typedef struct {
    size_t block;
    const anvil_instr_t *after;
} definition_t;

/* False for a value neither an instruction nor a parameter defines (a
 * constant, a global's address), which an instruction on the edge makes. */
static bool definition_of(const load_elim_t *pass, const anvil_value_t *value, const anvil_instr_t *added, size_t missing, definition_t *at)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    if (value->kind == ANVIL_VAL_PARAM) {
        *at = (definition_t){ cfg->entry, cfg->blocks[cfg->entry]->first };
        return true;
    }
    if (value->kind != ANVIL_VAL_INSTR)
        return false;
    const anvil_instr_t *instr = value->data.instr;
    if (instr->parent) {
        *at = (definition_t){ anvil_opt_cfg_index(cfg, instr->parent), instr->next };
        return true;
    }
    if (instr == added) {
        *at = (definition_t){ missing, cfg->blocks[missing]->last };
        return true;
    }
    size_t item = merge_index(pass, value);
    if (item != SIZE_MAX) {
        *at = (definition_t){ pass->phis[item].block, cfg->blocks[pass->phis[item].block]->first };
        return true;
    }
    for (size_t step = 0; step < pass->step_count; step++) {
        if (pass->steps[step] == instr) {
            *at = (definition_t){ anvil_opt_cfg_index(cfg, pass->step_position[step]->parent), pass->step_position[step] };
            return true;
        }
    }
    return false;
}

/* Whether `value`, defined in block `def`, is read from `at` on: from there
 * to the end of its block (whose PHIs are no reads there) and in the blocks
 * control reaches from there, before it enters `stop` (SIZE_MAX: none) or
 * comes back to `def`, whose PHIs alone may still read it, around a cycle.
 * A definition of the value met in the first block ends the path.  True
 * past the search's budget (ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS, shared with the search). */
static bool read_from(load_elim_t *pass, const anvil_value_t *value, size_t def, definition_t at, size_t stop)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t count = 0;
    bool read = false;
    pass->worklist[count++] = at.block;
    for (size_t head = 0; head < count && !read; head++) {
        size_t block = pass->worklist[head];
        bool first = head == 0, onward = first || block != def;
        for (const anvil_instr_t *instr = first ? at.after : cfg->blocks[block]->first; instr && !read; instr = instr->next) {
            if (first && instr->result == value) {
                onward = false;
                break;
            }
            if (!onward && instr->op != ANVIL_OP_PHI)
                break;
            read = ++pass->scanned > ANVIL_OPT_PATH_SEARCH_INSTRUCTIONS;
            for (size_t operand = 0; !read && !(first && instr->op == ANVIL_OP_PHI) && operand < instr->num_operands; operand++)
                read = instr->operands[operand] == value;
        }
        for (size_t edge = cfg->successor_offsets[block]; onward && edge < cfg->successor_offsets[block + 1]; edge++) {
            size_t successor = cfg->successors[edge];
            if (successor != stop && !pass->reached[successor]) {
                pass->reached[successor] = true;
                pass->worklist[count++] = successor;
            }
        }
    }
    for (size_t item = 0; item < count; item++)
        pass->reached[pass->worklist[item]] = false;
    return read;
}

/* Whether `value` reaches another PHI than `phi` at `block`: one linked
 * there, or one of the merge's own at another block, or the load's users
 * as the merge's result.  Each takes a register of its own. */
static bool feeds_another(const load_elim_t *pass, const anvil_instr_t *phi, size_t block, const anvil_value_t *value, const anvil_value_t *result)
{
    if (value == result && phi->result != result)
        return true;
    for (const anvil_instr_t *other = pass->cfg.blocks[block]->first; other && other->op == ANVIL_OP_PHI; other = other->next)
        for (size_t operand = 0; operand < other->num_operands; operand++)
            if (other->operands[operand] == value)
                return true;
    for (size_t item = 0; item < pass->phi_count; item++) {
        const anvil_instr_t *other = pass->phis[item].phi;
        for (size_t operand = 0; other != phi && !pass->phis[item].replacement && operand < other->num_operands; operand++)
            if (other->operands[operand] == value)
                return true;
    }
    return false;
}

/* What a copy on the edge from `block` costs: one instruction, and a jump
 * where the block has several successors, as the copy splits the edge. */
static size_t copy_cost(const anvil_opt_cfg_t *cfg, size_t block)
{
    for (size_t edge = cfg->successor_offsets[block] + 1; edge < cfg->successor_offsets[block + 1]; edge++)
        if (cfg->successors[edge] != cfg->successors[cfg->successor_offsets[block]])
            return 2;
    return 1;
}

/* The copies one PHI of the merge takes (copy_cost each).  An incoming value
 * copies when it is a constant, is defined in the PHI's block (carried
 * around a cycle), is read past the join, or feeds another PHI.  The others
 * share the PHI's register unless two of them are live together (one read
 * where the other is defined, before the join): then one value takes the
 * register and the edges of the others copy.  Which one is the register
 * allocator's choice, not this pass's (it may well copy on the edge a jump
 * must split), so the count is the dearest: the value whose edges cost
 * least is the one counted as taking the register. */
static size_t phi_copies(load_elim_t *pass, size_t item, const anvil_instr_t *added, size_t missing, const anvil_value_t *result)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    const anvil_instr_t *phi = pass->phis[item].phi;
    size_t block = pass->phis[item].block, cost = 0, shared = 0, cheapest = SIZE_MAX;
    /* A join search sees at most ANVIL_OPT_PATH_SEARCH_BLOCKS blocks, so a PHI of the
     * merge has no more incoming values. */
    if (phi->num_operands > ANVIL_OPT_PATH_SEARCH_BLOCKS + 1)
        return SIZE_MAX / 2;
    bool live[ANVIL_OPT_PATH_SEARCH_BLOCKS + 1] = { false };
    definition_t at[ANVIL_OPT_PATH_SEARCH_BLOCKS + 1];
    definition_t entry = { block, cfg->blocks[block]->first };
    for (size_t operand = 0; operand < phi->num_operands; operand++) {
        const anvil_value_t *value = phi->operands[operand];
        if (value == phi->result)
            continue;
        bool defined = definition_of(pass, value, added, missing, &at[operand]);
        /* The merge's own values are read by its PHIs and the load's users alone. */
        bool existing = defined && (value->kind == ANVIL_VAL_PARAM || value->data.instr->parent);
        if (!defined || at[operand].block == block || feeds_another(pass, phi, block, value, result) ||
            (existing && read_from(pass, value, at[operand].block, entry, SIZE_MAX)))
            cost += copy_cost(cfg, anvil_opt_cfg_index(cfg, phi->phi_blocks[operand]));
        else
            live[operand] = true;
    }
    for (size_t operand = 0; operand < phi->num_operands; operand++) {
        const anvil_value_t *value = phi->operands[operand];
        bool together = false;
        for (size_t other = 0; live[operand] && !together && other < phi->num_operands; other++) {
            const anvil_value_t *incoming = phi->operands[other];
            together = live[other] && incoming != value &&
                       (read_from(pass, value, at[operand].block, at[other], block) || read_from(pass, incoming, at[other].block, at[operand], block));
        }
        if (!together)
            continue;
        size_t group = 0;
        for (size_t same = 0; same < phi->num_operands; same++)
            if (live[same] && phi->operands[same] == value)
                group += copy_cost(cfg, anvil_opt_cfg_index(cfg, phi->phi_blocks[same]));
        shared += copy_cost(cfg, anvil_opt_cfg_index(cfg, phi->phi_blocks[operand]));
        cheapest = group < cheapest ? group : cheapest;
    }
    return cost + (cheapest == SIZE_MAX ? 0 : shared - cheapest);
}

/* Whether the merge runs fewer instructions than the load it removes, every
 * edge into a join counted alike (no branch probabilities): the load ran
 * once per edge into its block; the merge runs the forwarding shifts (a
 * truncation or a reinterpretation reads the low part of its operand's
 * register), the added load, and the PHIs' copies (phi_copies). */
static bool merge_pays(load_elim_t *pass, size_t origin, const anvil_instr_t *added, size_t missing, const anvil_value_t *result)
{
    size_t cost = added ? 1 : 0;
    for (size_t step = 0; step < pass->step_count; step++)
        cost += pass->steps[step]->op == ANVIL_OP_SHR;
    for (size_t item = 0; item < pass->phi_count && cost < pass->distinct[origin]; item++)
        if (!pass->phis[item].replacement)
            cost += phi_copies(pass, item, added, missing, result);
    return cost < pass->distinct[origin];
}

/* Whether a load added at the end of a predecessor of the load's block
 * runs only where the load would have: nothing before the load in its
 * block may trap or leave, unless the address cannot fault. */
static bool load_runs_after(const anvil_instr_t *load)
{
    if (anvil_memory_cannot_fault(load->operands[0], load->result->type->size))
        return true;
    for (const anvil_instr_t *instr = load->parent->first; instr != load; instr = instr->next)
        if (anvil_opt_may_leave(instr))
            return false;
    return true;
}

/* Frees the instructions the search made and did not link, newest first,
 * as long as they are the context's newest. */
static void discard_detached(load_elim_t *pass, const anvil_instr_t *added)
{
    for (anvil_instr_t *instr = pass->ctx->owned_instrs; instr && !instr->parent; instr = pass->ctx->owned_instrs) {
        bool made = instr == added;
        for (size_t item = 0; !made && item < pass->phi_count; item++)
            made = pass->phis[item].phi == instr;
        for (size_t step = 0; !made && step < pass->step_count; step++)
            made = pass->steps[step] == instr;
        if (!made)
            break;
        anvil_instr_discard_new(pass->ctx, instr);
    }
}

static void forget_search(load_elim_t *pass)
{
    for (size_t item = 0; item < pass->seen_count; item++)
        pass->facts[pass->seen[item]] = (block_fact_t){ 0 };
    pass->seen_count = 0;
    pass->phi_count = 0;
    pass->step_count = 0;
}

static anvil_instr_t *add_phi(load_elim_t *pass, const anvil_instr_t *load, size_t block)
{
    anvil_instr_t *phi = anvil_opt_make_phi(pass->ctx, load->result->type, pass->distinct[block], "load.merge");
    if (phi)
        pass->phis[pass->phi_count++] = (merge_phi_t){ phi, block, NULL };
    return phi;
}

/* The value the load reads, merged from the predecessors of its block
 * (each block's end, all paths ending in accesses that give it), with a
 * load added on one predecessor that has none; NULL when there is none
 * or the search ends, *failed when an allocation fails (nothing changed).
 * Only scalars merge: PHIs carry no aggregate (as mem2reg's and LICM's). */
static anvil_value_t *merge_at_join(load_elim_t *pass, anvil_instr_t *load, bool *failed)
{
    const anvil_opt_cfg_t *cfg = &pass->cfg;
    size_t origin = anvil_opt_cfg_index(cfg, load->parent);
    block_fact_t prefix = { 0 };
    pass->scanned = 0;
    if (!anvil_opt_scalar_type(load->result->type) || origin == cfg->entry || !predecessors_reachable(cfg, origin) ||
        scan_back(pass, load->prev, load, &prefix) != BLOCK_TRANSPARENT)
        return NULL;

    anvil_value_t *known = remembered_value(pass, load->parent, load);
    if (known)
        return known;
    if (!explore(pass, load, origin)) {
        forget_search(pass);
        return NULL;
    }
    solve_availability(pass);

    size_t predecessors = pass->distinct[origin], missing = SIZE_MAX, unavailable = 0;
    for (size_t edge = cfg->predecessor_offsets[origin]; edge < cfg->predecessor_offsets[origin + 1]; edge++) {
        size_t predecessor = cfg->predecessors[edge];
        if (pass->first_edges[edge] && !pass->facts[predecessor].available) {
            unavailable++;
            missing = predecessor;
        }
    }
    /* A load added on the one predecessor without the value: its only
     * successor is the load's block, which does not dominate it (a loop
     * keeps the load at its header rather than carrying the value). */
    bool insert = unavailable == 1 && predecessors > 1 && cfg->successor_offsets[missing + 1] - cfg->successor_offsets[missing] == 1 &&
                  !anvil_opt_cfg_dominates(cfg, origin, missing) && load_runs_after(load);
    if (unavailable == predecessors || (unavailable && !insert)) {
        forget_search(pass);
        return NULL;
    }

    for (size_t edge = cfg->predecessor_offsets[origin]; edge < cfg->predecessor_offsets[origin + 1]; edge++)
        if (cfg->predecessors[edge] != missing)
            mark_needed(pass, cfg->predecessors[edge]);

    bool ok = true;
    for (size_t item = 0; ok && item < pass->seen_count; item++) {
        size_t block = pass->seen[item];
        block_fact_t *fact = &pass->facts[block];
        if (!fact->needed)
            continue;
        if (fact->state == BLOCK_TRANSPARENT && pass->distinct[block] > 1) {
            ok = (fact->phi = add_phi(pass, load, block)) != NULL;
        } else if (fact->state == BLOCK_DEFINES && !fact->value) {
            size_t count = 0;
            fact->value = anvil_opt_forward_build(pass->ctx, &fact->plan, pass->steps + pass->step_count, &count);
            for (size_t step = 0; step < count; step++)
                pass->step_position[pass->step_count++] = fact->access->next;
            ok = fact->value != NULL;
        }
    }
    anvil_instr_t *merge = ok && predecessors > 1 ? add_phi(pass, load, origin) : NULL;
    ok = ok && (merge || predecessors == 1);
    anvil_instr_t *added = ok && insert ? anvil_instr_create(pass->ctx, ANVIL_OP_LOAD, load->result->type, "load.pre") : NULL;
    ok = ok && (!insert || (added && anvil_instr_add_operand(added, load->operands[0]) && anvil_instr_copy_attributes(added, load)));
    /* An address that cannot fault lets the added load run where the
     * removed one would not: its alias class promises nothing there. */
    if (added)
        added->memory_access.alias_class = NULL;
    if (!ok) {
        *failed = true;
        discard_detached(pass, added);
        forget_search(pass);
        return NULL;
    }

    for (size_t item = 0; item < pass->phi_count; item++) {
        anvil_instr_t *phi = pass->phis[item].phi;
        size_t block = pass->phis[item].block;
        for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++) {
            size_t predecessor = cfg->predecessors[edge];
            if (pass->first_edges[edge])
                anvil_opt_phi_append(phi, phi == merge && predecessor == missing ? added->result : value_at_end(pass, predecessor), cfg->blocks[predecessor]);
        }
    }
    anvil_value_t *result = merge ? merge->result : value_at_end(pass, single_predecessor(cfg, origin));
    drop_single_value_phis(pass);
    result = resolve(pass, result);
    if (!merge_pays(pass, origin, added, missing, result)) {
        discard_detached(pass, added);
        forget_search(pass);
        return NULL;
    }

    for (size_t item = 0; item < pass->phi_count; item++)
        if (!pass->phis[item].replacement)
            anvil_opt_insert_before(cfg->blocks[pass->phis[item].block]->first, pass->phis[item].phi);
    for (size_t step = 0; step < pass->step_count; step++)
        anvil_opt_insert_before(pass->step_position[step], pass->steps[step]);
    if (added)
        anvil_opt_insert_before(cfg->blocks[missing]->last, added);
    forget_search(pass);
    return result;
}

static void remember(load_elim_t *pass, const anvil_instr_t *load, anvil_value_t *value)
{
    if (pass->remembered_count < REMEMBERED_LIMIT && !remembered_value(pass, load->parent, load))
        pass->remembered[pass->remembered_count++] = (remembered_t){ load->parent, load->operands[0], load->result->type, value };
}

/* Replaces the load by `value` and erases it; the values remembered follow. */
static void replace_load(load_elim_t *pass, anvil_instr_t *load, anvil_value_t *value)
{
    anvil_value_t *old = load->result;
    anvil_opt_replace_uses_in_func(pass->func, old, value);
    for (size_t item = 0; item < pass->remembered_count; item++)
        if (pass->remembered[item].value == old)
            pass->remembered[item].value = value;
    anvil_opt_erase_instr(load);
}

/* Replaces `load` by the value available to it; false when an allocation
 * fails. */
static bool eliminate(load_elim_t *pass, anvil_instr_t *load, bool *changed)
{
    if (load->memory_access.is_volatile || load->num_operands != 1 || !load->result)
        return true;
    size_t block = anvil_opt_cfg_index(&pass->cfg, load->parent);
    if (block == SIZE_MAX || pass->cfg.rpo_rank[block] == SIZE_MAX)
        return true;

    anvil_opt_forward_t plan;
    anvil_instr_t *access = find_available(pass, load, &plan);
    if (access) {
        anvil_instr_t *steps[ANVIL_OPT_FORWARD_STEPS];
        size_t count = 0;
        anvil_value_t *value = anvil_opt_forward_build(pass->ctx, &plan, steps, &count);
        if (!value)
            return false;
        for (size_t step = 0; step < count; step++)
            anvil_opt_insert_before(load, steps[step]);
        replace_load(pass, load, value);
        *changed = true;
        return true;
    }

    bool failed = false;
    anvil_value_t *merged = merge_at_join(pass, load, &failed);
    if (failed)
        return false;
    if (!merged)
        return true;
    remember(pass, load, merged);
    replace_load(pass, load, merged);
    *changed = true;
    return true;
}

anvil_pass_result_t anvil_pass_load_elim(anvil_func_t *func)
{
    if (!func || !func->parent || !func->parent->ctx)
        return ANVIL_PASS_RUN_ERROR;
    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (!func->blocks) return ANVIL_PASS_RUN_UNCHANGED;

    load_elim_t *pass = anvil_ctx_calloc(ctx, 1, sizeof(*pass));
    if (!pass)
        return ANVIL_PASS_RUN_ERROR;
    pass->ctx = ctx;
    pass->func = func;
    if (!anvil_opt_cfg_build(func, &pass->cfg)) {
        free(pass);
        return ANVIL_PASS_RUN_ERROR;
    }
    size_t count = pass->cfg.count;
    pass->visited = anvil_ctx_calloc(ctx, count, sizeof(*pass->visited));
    pass->reached = anvil_ctx_calloc(ctx, count, sizeof(*pass->reached));
    /* The join search's worklist may hold a block once per edge into it,
     * the load's block twice. */
    pass->worklist = anvil_ctx_calloc(ctx, count + 2 * pass->cfg.predecessor_offsets[count], sizeof(*pass->worklist));
    pass->facts = anvil_ctx_calloc(ctx, count, sizeof(*pass->facts));
    pass->first_edges = anvil_ctx_calloc(ctx, pass->cfg.predecessor_offsets[count] + 1, sizeof(*pass->first_edges));
    pass->distinct = anvil_ctx_calloc(ctx, count, sizeof(*pass->distinct));

    bool ok = pass->visited && pass->reached && pass->worklist && pass->facts && pass->first_edges && pass->distinct;
    if (ok)
        count_predecessors(pass, pass->worklist);
    bool changed = false;
    for (anvil_block_t *block = func->blocks; ok && block; block = block->next) {
        for (anvil_instr_t *instr = block->first; ok && instr;) {
            anvil_instr_t *next = instr->next;
            if (instr->op == ANVIL_OP_LOAD)
                ok = eliminate(pass, instr, &changed);
            instr = next;
        }
    }

    free(pass->visited);
    free(pass->reached);
    free(pass->worklist);
    free(pass->facts);
    free(pass->first_edges);
    free(pass->distinct);
    anvil_opt_cfg_destroy(&pass->cfg);
    free(pass);
    if (!ok || anvil_ctx_get_last_error(ctx) != ANVIL_OK)
        return ANVIL_PASS_RUN_ERROR;
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
