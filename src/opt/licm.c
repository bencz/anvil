/* Speculate only nontrapping integer and address operations into loop
 * preheaders.
 *
 * An address `gep T p, a + b` in a loop, with p and a invariant and b not,
 * splits into `gep T (gep T p, a), b`: the invariant part leaves the loop,
 * and the access left inside indexes an invariant base by b alone (the form
 * loop passes and indexed address modes take).  The split is exact when the
 * index is pointer-wide, or narrower and without wrap: the GEP extends each
 * index in its signedness, and ext(a + b) = ext(a) + ext(b) then.
 *
 * Likewise `gep T (gep T p, b), a`, with p and a invariant, b not, and the
 * inner GEP read only by such steps, becomes `gep T (gep T p, a), b`: each
 * GEP extends its own index, so the two steps commute exactly. */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "loop_utils.h"

#include <stdlib.h>
#include <string.h>

static bool operands_available(const anvil_opt_cfg_t *cfg, const anvil_instr_t *instr, size_t preheader)
{
    for (size_t operand = 0; operand < instr->num_operands; operand++)
    {
        const anvil_value_t *value = instr->operands[operand];
        if (value->kind != ANVIL_VAL_INSTR)
            continue;

        size_t definition = anvil_opt_cfg_index(cfg, value->data.instr->parent);
        if (!anvil_opt_cfg_dominates(cfg, definition, preheader))
            return false;
    }

    return true;
}

static void move_before_terminator(anvil_instr_t *instr, anvil_block_t *preheader)
{
    anvil_opt_erase_instr(instr);
    anvil_instr_t *terminator = preheader->last;
    instr->parent = preheader;
    instr->prev = terminator->prev;
    instr->next = terminator;
    if (terminator->prev)
        terminator->prev->next = instr;
    else
        preheader->first = instr;

    terminator->prev = instr;
}

/* Whether `value` is defined outside the loop, where it dominates block
 * `entry` (the preheader, or the header while the loop has none). */
static bool defined_outside(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t entry, const anvil_value_t *value)
{
    if (value->kind != ANVIL_VAL_INSTR)
        return true;
    size_t definition = anvil_opt_cfg_index(cfg, value->data.instr->parent);
    return !anvil_loop_contains(loops, loop, definition) && anvil_opt_cfg_dominates(cfg, definition, entry);
}

/* The function's readers, built on first use and dropped at the end of a
 * sweep over a loop.  Within a sweep, a split or swap only adds readers to
 * values the reader rules below weigh for profit, never for exactness, and
 * frees nothing: each reader listed is checked for what it reads now. */
typedef struct {
    anvil_func_t *func;
    anvil_def_use_t graph;
    bool built;
    bool failed;
} readers_t;

/* The snapshot, NULL once its build failed (the context records the
 * failure, which the pass reports: no later candidate builds again). */
static const anvil_def_use_t *reader_graph(readers_t *readers)
{
    if (!readers->built && !readers->failed)
    {
        readers->built = anvil_def_use_build(readers->func, &readers->graph);
        readers->failed = !readers->built;
    }
    return readers->built ? &readers->graph : NULL;
}

static void readers_drop(readers_t *readers)
{
    if (readers->built)
        anvil_def_use_destroy(&readers->graph);
    readers->built = false;
}

/* The side of `gep`'s last index, a sum, that is defined outside the loop
 * (0 or 1), when `gep` has the form that splits (see the header): its base
 * and every other index from outside, the sum's other side from inside;
 * 2 otherwise. */
static size_t invariant_side(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t entry, size_t pointer_bits,
                             const anvil_instr_t *gep)
{
    if (gep->op != ANVIL_OP_GEP || gep->num_operands < 2 || !gep->result)
        return 2;
    /* The base and every index but the last from outside (an array's
     * element reached through `0, a + b`, say). */
    for (size_t operand = 0; operand + 1 < gep->num_operands; operand++)
        if (!defined_outside(cfg, loops, loop, entry, gep->operands[operand]))
            return 2;
    anvil_value_t *index = gep->operands[gep->num_operands - 1];
    anvil_instr_t *sum = index->kind == ANVIL_VAL_INSTR ? index->data.instr : NULL;
    if (!sum || sum->op != ANVIL_OP_ADD || sum->num_operands != 2 || !anvil_memory_index_distributes(sum, pointer_bits / 8))
        return 2;
    size_t side = defined_outside(cfg, loops, loop, entry, sum->operands[0]) ? 0 : defined_outside(cfg, loops, loop, entry, sum->operands[1]) ? 1 : 2;
    if (side == 2 || defined_outside(cfg, loops, loop, entry, sum->operands[1 - side]))
        return 2;
    /* A global's address plus a constant is a constant address, which the
     * access folds or rematerializes; it gains nothing from a split. */
    bool constant_part = sum->operands[side]->kind == ANVIL_VAL_CONST_INT;
    for (size_t operand = 0; constant_part && operand + 1 < gep->num_operands; operand++)
        constant_part = gep->operands[operand]->kind != ANVIL_VAL_INSTR && gep->operands[operand]->kind != ANVIL_VAL_PARAM;
    return constant_part ? 2 : side;
}

/* The invariant side of `gep`'s last index when the split pays (see
 * invariant_side), 2 otherwise.  A reader of the sum that does not split
 * the same way keeps the sum in the loop, and the split would only add a
 * register live across it.  When every reader is a GEP of the loop that
 * splits over the sum as its last index, the sum leaves the loop with the
 * last split, and the loop keeps one base per GEP instead of each GEP's
 * base and the sum's invariant part. */
static size_t split_side(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t entry, size_t pointer_bits,
                         readers_t *readers, const anvil_instr_t *gep)
{
    size_t side = invariant_side(cfg, loops, loop, entry, pointer_bits, gep);
    const anvil_def_use_t *graph = side == 2 ? NULL : reader_graph(readers);
    if (!graph)
        return 2;
    const anvil_value_t *sum = gep->operands[gep->num_operands - 1];
    size_t definition = anvil_def_use_definition(graph, sum);
    if (definition == SIZE_MAX)
        return 2;
    for (size_t use = graph->use_offsets[definition]; use < graph->use_offsets[definition + 1]; use++)
    {
        const anvil_instr_t *instr = graph->instructions[graph->users[use]];
        if (instr == gep)
            continue;
        for (size_t operand = 0; operand < instr->num_operands; operand++)
            if (instr->operands[operand] == sum &&
                (operand + 1 != instr->num_operands || !anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, instr->parent)) ||
                 invariant_side(cfg, loops, loop, entry, pointer_bits, instr) == 2))
                return 2;
    }
    return side;
}

/* Whether `gep` steps from an address of the loop by an invariant that is
 * not a constant (which the access takes as a displacement): one index over
 * the element type of `inner`, its base. */
static bool steps_invariantly(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t entry, const anvil_instr_t *gep,
                              const anvil_instr_t *inner)
{
    return gep->op == ANVIL_OP_GEP && gep->num_operands == 2 && gep->result && gep->operands[0] == inner->result && gep->aux_type == inner->aux_type &&
           gep->operands[1]->kind != ANVIL_VAL_CONST_INT && defined_outside(cfg, loops, loop, entry, gep->operands[1]) &&
           anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, gep->parent));
}

/* The inner GEP of `gep` when the two swap (see the header): one index
 * each over one element type, `gep`'s index invariant and not a constant,
 * the inner GEP's base invariant and its index not, and every reader of
 * the inner GEP such a step (then the inner GEP leaves the loop's work
 * with the last swap, and each reader keeps one base); NULL otherwise. */
static anvil_instr_t *swappable_inner(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t entry,
                                      readers_t *readers, const anvil_instr_t *gep)
{
    if (gep->op != ANVIL_OP_GEP || gep->num_operands != 2 || gep->operands[0]->kind != ANVIL_VAL_INSTR)
        return NULL;
    anvil_instr_t *inner = gep->operands[0]->data.instr;
    if (inner->op != ANVIL_OP_GEP || inner->num_operands != 2 || !inner->result || !steps_invariantly(cfg, loops, loop, entry, gep, inner) ||
        !anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, inner->parent)) || !defined_outside(cfg, loops, loop, entry, inner->operands[0]) ||
        defined_outside(cfg, loops, loop, entry, inner->operands[1]))
        return NULL;
    const anvil_def_use_t *graph = reader_graph(readers);
    size_t definition = graph ? anvil_def_use_definition(graph, inner->result) : SIZE_MAX;
    if (definition == SIZE_MAX)
        return NULL;
    for (size_t use = graph->use_offsets[definition]; use < graph->use_offsets[definition + 1]; use++)
    {
        const anvil_instr_t *instr = graph->instructions[graph->users[use]];
        for (size_t operand = 0; operand < instr->num_operands; operand++)
            if (instr->operands[operand] == inner->result && (operand != 0 || !steps_invariantly(cfg, loops, loop, entry, instr, inner)))
                return NULL;
    }
    return inner;
}

/* Swaps `gep`'s indexes with its inner GEP's (see the header), the
 * invariant step placed in the preheader; false when they do not swap. */
static bool swap_invariant_index(anvil_ctx_t *ctx, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t preheader,
                                 readers_t *readers, anvil_instr_t *gep)
{
    anvil_instr_t *inner = swappable_inner(cfg, loops, loop, preheader, readers, gep);
    if (!inner)
        return false;
    /* As `gep T p, b + a` split with a first. */
    anvil_value_t *stepped = gep->operands[0];
    gep->operands[0] = inner->operands[0];
    if (anvil_opt_split_gep(ctx, gep, cfg->blocks[preheader]->last, gep->operands[1], inner->operands[1]))
        return true;
    gep->operands[0] = stepped;
    return false;
}

/* Splits `gep` (see the header) with its invariant part placed in the
 * preheader; false when it has no such form. */
static bool split_invariant_index(anvil_ctx_t *ctx, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop,
                                  size_t preheader, size_t pointer_bits, readers_t *readers, anvil_instr_t *gep)
{
    size_t side = split_side(cfg, loops, loop, preheader, pointer_bits, readers, gep);
    if (side == 2)
        return false;
    anvil_instr_t *sum = gep->operands[gep->num_operands - 1]->data.instr;
    return anvil_opt_split_gep(ctx, gep, cfg->blocks[preheader]->last, sum->operands[side], sum->operands[1 - side]);
}

/* Whether an instruction of the loop may write memory `call` reads. */
static bool loop_writes_read_memory(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_instr_t *call)
{
    for (size_t block = 0; block < cfg->count; block++)
    {
        if (!anvil_loop_contains(loops, loop, block))
            continue;
        for (const anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next)
            if (anvil_opt_changes_call_memory(instr, call))
                return true;
    }
    return false;
}

/* Whether `instr` may run in the preheader once its operands are there:
 * speculatable; or a call that returns the same value each time
 * (anvil_opt_call_repeatable: the loop writes nothing it reads) and either
 * need not run where it is (anvil_opt_call_kept) or runs first on entry:
 * in the header after nothing but PHIs and speculatable instructions, so
 * the preheader (whose one successor is the header) runs it where the
 * first iteration did, and it would trap or not return there alike. */
static bool hoistable(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_instr_t *instr)
{
    if (!instr->result)
        return false;
    if (instr->op != ANVIL_OP_CALL)
        return anvil_opt_speculatable(instr);
    if (!anvil_opt_call_repeatable(instr) ||
        ((anvil_opt_call_effects(instr) & ANVIL_EFFECT_READ_MEMORY) && loop_writes_read_memory(cfg, loops, loop, instr)))
        return false;
    if (!anvil_opt_call_kept(instr))
        return true;
    if (instr->parent != cfg->blocks[loops->loops[loop].header])
        return false;
    for (const anvil_instr_t *before = instr->prev; before; before = before->prev)
        if (before->op != ANVIL_OP_PHI && !anvil_opt_speculatable(before))
            return false;
    return true;
}

static bool has_hoistable_root(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, size_t pointer_bits, readers_t *readers)
{
    size_t header = loops->loops[loop].header;
    if (header == cfg->entry)
        return false;

    for (size_t block = 0; block < cfg->count; block++)
    {
        if (!anvil_loop_contains(loops, loop, block))
            continue;

        for (anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next)
        {
            if (split_side(cfg, loops, loop, header, pointer_bits, readers, instr) != 2 || swappable_inner(cfg, loops, loop, header, readers, instr))
                return true;
            if (!hoistable(cfg, loops, loop, instr))
                continue;

            bool available = true;
            for (size_t operand = 0; operand < instr->num_operands && available; operand++)
                available = defined_outside(cfg, loops, loop, header, instr->operands[operand]);
            if (available)
                return true;
        }
    }

    return false;
}

enum { PROMOTE_ACCESS_LIMIT = 64, PROMOTE_EXIT_LIMIT = 4 };


static anvil_type_t *access_type(const anvil_instr_t *access)
{
    return access->op == ANVIL_OP_LOAD ? access->result->type : access->operands[0]->type;
}

static size_t access_size(const anvil_instr_t *access)
{
    return access_type(access)->size;
}

static anvil_value_t *access_address(const anvil_instr_t *access)
{
    return access->op == ANVIL_OP_LOAD ? access->operands[0] : access->operands[1];
}


/* Scalar promotion: a cell the loop reaches through one invariant address
 * and nothing else in the loop may touch lives in a register.  Its value
 * goes to a stack slot, loaded before the loop and, if the loop stores it,
 * written back on each exit where a store happened (a flag slot: a store
 * the program did not make would be a data race); mem2reg then makes the
 * slots values.  The loop's calls have no escaping effect
 * (ANVIL_OPT_CALL_ESCAPES), and none may write the cell, nor read it when
 * the loop stores it (anvil_memory_call_touches); the loop has no atomic or
 * volatile access; the load before the loop cannot fault, as the
 * header (run on every entry) accesses the cell or its range is a known
 * object's. */
typedef struct {
    anvil_instr_t *accesses[PROMOTE_ACCESS_LIMIT];
    bool group[PROMOTE_ACCESS_LIMIT];
    size_t count;
    anvil_value_t *address;
    anvil_type_t *type;
    bool stored;
    anvil_instr_t *template_load, *template_store;
    size_t from[PROMOTE_EXIT_LIMIT], to[PROMOTE_EXIT_LIMIT], exits;
} promotion_plan;

/* The first cell of `loop` that may be promoted; nothing is changed.  An
 * address from outside the loop that dominates its header dominates the
 * preheader too, so a loop without one yet can be planned. */
static bool plan_promotion(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, promotion_plan *plan)
{
    plan->count = 0;
    size_t header = loops->loops[loop].header;
    /* mem2reg keeps the slots in values only when the entry has no
     * predecessors; a loop headed by the entry has no preheader. */
    if (header == cfg->entry || cfg->predecessor_offsets[cfg->entry + 1] != cfg->predecessor_offsets[cfg->entry])
        return false;
    for (size_t block = 0; block < cfg->count; block++)
    {
        if (!anvil_loop_contains(loops, loop, block))
            continue;
        for (anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next)
        {
            if (anvil_op_is_atomic(instr->op) || instr->memory_access.is_volatile || instr->op == ANVIL_OP_VA_START ||
                (instr->op == ANVIL_OP_CALL && (anvil_opt_call_effects(instr) & ANVIL_OPT_CALL_ESCAPES)))
                return false;
            bool touches = (instr->op == ANVIL_OP_CALL && (anvil_opt_call_effects(instr) & (ANVIL_EFFECT_READ_MEMORY | ANVIL_EFFECT_WRITE_MEMORY))) ||
                           anvil_op_is_mem(instr->op) || anvil_op_is_masked_access(instr->op);
            if (!touches && instr->op != ANVIL_OP_LOAD && (instr->op != ANVIL_OP_STORE || instr->num_operands != 2))
                continue;
            if (plan->count == PROMOTE_ACCESS_LIMIT)
                return false;
            plan->accesses[plan->count++] = instr;
        }
    }

    for (size_t candidate = 0; candidate < plan->count; candidate++)
    {
        anvil_instr_t *first = plan->accesses[candidate];
        if (first->op != ANVIL_OP_LOAD && first->op != ANVIL_OP_STORE)
            continue;
        anvil_value_t *address = access_address(first);
        anvil_type_t *type = access_type(first);
        size_t size = type->size;
        size_t definition = address->kind == ANVIL_VAL_INSTR ? anvil_opt_cfg_index(cfg, address->data.instr->parent) : SIZE_MAX;
        if (!size || !anvil_opt_scalar_type(type) ||
            (definition != SIZE_MAX && (anvil_loop_contains(loops, loop, definition) || !anvil_opt_cfg_dominates(cfg, definition, header))) ||
            (address->kind == ANVIL_VAL_INSTR && address->data.instr->op == ANVIL_OP_ALLOCA))
            continue;
        bool valid = true, safe = false;
        plan->address = address;
        plan->type = type;
        plan->stored = false;
        plan->template_load = plan->template_store = NULL;
        anvil_alias_result_t aliases[PROMOTE_ACCESS_LIMIT];
        for (size_t other = 0; other < plan->count; other++)
        {
            anvil_instr_t *access = plan->accesses[other];
            plan->group[other] = false;
            if (access->op == ANVIL_OP_CALL || anvil_op_is_mem(access->op))
                continue;
            anvil_value_t *where;
            size_t reach;
            bool write;
            aliases[other] = anvil_opt_access_range(access, &where, &reach, &write) ? anvil_memory_alias(where, reach, address, size) : ANVIL_ALIAS_MAY;
            plan->group[other] = (access->op == ANVIL_OP_LOAD || access->op == ANVIL_OP_STORE) && aliases[other] == ANVIL_ALIAS_MUST &&
                                 anvil_types_equal(access_type(access), type);
            if (plan->group[other])
            {
                plan->stored |= access->op == ANVIL_OP_STORE;
                safe |= anvil_opt_cfg_index(cfg, access->parent) == header;
                if (access->op == ANVIL_OP_LOAD && !plan->template_load)
                    plan->template_load = access;
                if (access->op == ANVIL_OP_STORE && !plan->template_store)
                    plan->template_store = access;
            }
        }
        const anvil_alias_class_t *cell_class = first->memory_access.alias_class;
        for (size_t other = 0; other < plan->count; other++)
            if (plan->group[other] && plan->accesses[other]->memory_access.alias_class != cell_class)
                cell_class = NULL;
        /* Another access that may overlap the cell conflicts when one side
         * writes: two reads of the same memory never do.  Alias classes
         * separate a store from a later load only (anvil_alias_class_t), so
         * they never let a store of the cell pass another store. */
        for (size_t other = 0; other < plan->count && valid; other++)
        {
            anvil_instr_t *access = plan->accesses[other];
            if (access->op == ANVIL_OP_CALL)
                valid = !anvil_memory_call_touches(access, address, true) && (!plan->stored || !anvil_memory_call_touches(access, address, false));
            else if (anvil_op_is_mem(access->op))
                valid = !anvil_memory_block_touches(access, address, size, true) && (!plan->stored || !anvil_memory_block_touches(access, address, size, false));
            else if (plan->group[other] || aliases[other] == ANVIL_ALIAS_NO ||
                     (!plan->stored && (access->op == ANVIL_OP_LOAD || access->op == ANVIL_OP_MASKED_LOAD)))
                valid = true;
            else if (access->op == ANVIL_OP_LOAD)
                valid = anvil_memory_alias_class(address, size, cell_class, access_address(access), access_size(access),
                                                 access->memory_access.alias_class) == ANVIL_ALIAS_NO;
            else
                valid = !plan->stored && access->op == ANVIL_OP_STORE &&
                        anvil_memory_alias_class(access_address(access), access_size(access), access->memory_access.alias_class, address, size,
                                                 cell_class) == ANVIL_ALIAS_NO;
        }
        const anvil_value_t *object;
        size_t offset;
        if (!valid || (!safe && !anvil_memory_bounded_range(address, size, &object, &offset)))
            continue;

        /* The loop's exit edges, where a stored cell is written back. */
        plan->exits = 0;
        bool fits = true;
        for (size_t block = 0; block < cfg->count && fits && plan->stored; block++)
        {
            if (!anvil_loop_contains(loops, loop, block))
                continue;
            for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
            {
                size_t successor = cfg->successors[edge];
                bool seen = false;
                for (size_t index = 0; index < plan->exits; index++)
                    seen |= plan->from[index] == block && plan->to[index] == successor;
                if (anvil_loop_contains(loops, loop, successor) || seen)
                    continue;
                if (plan->exits == PROMOTE_EXIT_LIMIT)
                {
                    fits = false;
                    break;
                }
                plan->from[plan->exits] = block;
                plan->to[plan->exits++] = successor;
            }
        }
        if (fits)
            return true;
    }
    return false;
}

/* Applies the plan: everything is created before the IR changes. */
static anvil_pass_result_t promote_memory(anvil_ctx_t *ctx, anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops,
                                          size_t loop, size_t preheader)
{
    promotion_plan plan;
    if (!plan_promotion(cfg, loops, loop, &plan))
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_value_t *address = plan.address;
    anvil_type_t *type = plan.type;
    anvil_type_t *pointer = anvil_type_ptr(ctx, type), *flag_type = anvil_type_i1(ctx), *flag_pointer = anvil_type_ptr(ctx, flag_type);
    anvil_value_t *yes = anvil_const_i1(ctx, true), *no = anvil_const_i1(ctx, false);
    anvil_instr_t *slot = pointer ? anvil_instr_create(ctx, ANVIL_OP_ALLOCA, pointer, "promoted.slot") : NULL;
    anvil_instr_t *flag = plan.stored && flag_pointer ? anvil_instr_create(ctx, ANVIL_OP_ALLOCA, flag_pointer, "promoted.stored") : NULL;
    anvil_instr_t *initial = anvil_opt_make_instr(ctx, ANVIL_OP_LOAD, type, address, NULL, "promoted");
    anvil_instr_t *keep = slot && initial ? anvil_opt_make_instr(ctx, ANVIL_OP_STORE, ctx->type_void, initial->result, slot->result, NULL) : NULL;
    anvil_instr_t *clear = flag && no ? anvil_opt_make_instr(ctx, ANVIL_OP_STORE, ctx->type_void, no, flag->result, NULL) : NULL;
    if (!keep || (plan.stored && (!clear || !yes)) || (plan.template_load && !anvil_instr_copy_attributes(initial, plan.template_load)))
        return ANVIL_PASS_RUN_ERROR;
    /* The preheader's load may run where the loop's would not: no store
     * order makes its alias class's promise there (anvil_alias_class_t). */
    initial->memory_access.alias_class = NULL;
    anvil_instr_t *marks[PROMOTE_ACCESS_LIMIT] = { NULL };
    /* A write-back stands for whichever of the cell's stores ran last: it
     * keeps their alias class only when they all share one. */
    const anvil_alias_class_t *written = plan.template_store ? plan.template_store->memory_access.alias_class : NULL;
    for (size_t index = 0; index < plan.count && plan.stored; index++)
    {
        if (plan.group[index] && plan.accesses[index]->op == ANVIL_OP_STORE && plan.accesses[index]->memory_access.alias_class != written)
            written = NULL;
        if (plan.group[index] && plan.accesses[index]->op == ANVIL_OP_STORE && !(marks[index] = anvil_opt_make_instr(ctx, ANVIL_OP_STORE, ctx->type_void, yes, flag->result, NULL)))
            return ANVIL_PASS_RUN_ERROR;
    }
    /* Each exit edge: test the flag, write back where a store happened. */
    anvil_block_t *tests[PROMOTE_EXIT_LIMIT], *writes[PROMOTE_EXIT_LIMIT], *joins[PROMOTE_EXIT_LIMIT];
    for (size_t exit = 0; exit < plan.exits; exit++)
    {
        tests[exit] = anvil_block_prepare(func, "promoted.exit");
        writes[exit] = anvil_block_prepare(func, "promoted.write");
        joins[exit] = anvil_block_prepare(func, "promoted.join");
        anvil_instr_t *test = flag ? anvil_opt_make_instr(ctx, ANVIL_OP_LOAD, flag_type, flag->result, NULL, "promoted") : NULL;
        anvil_instr_t *branch = test ? anvil_opt_make_instr(ctx, ANVIL_OP_BR_COND, ctx->type_void, test->result, NULL, NULL) : NULL;
        anvil_instr_t *value = anvil_opt_make_instr(ctx, ANVIL_OP_LOAD, type, slot->result, NULL, "promoted");
        anvil_instr_t *write = value ? anvil_opt_make_instr(ctx, ANVIL_OP_STORE, ctx->type_void, value->result, address, NULL) : NULL;
        anvil_instr_t *to_join = anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL);
        anvil_instr_t *to_exit = anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL);
        if (!tests[exit] || !writes[exit] || !joins[exit] || !branch || !write || !to_join || !to_exit ||
            !anvil_instr_copy_attributes(write, plan.template_store))
            return ANVIL_PASS_RUN_ERROR;
        write->memory_access.alias_class = written;
        branch->true_block = writes[exit];
        branch->false_block = joins[exit];
        to_join->true_block = joins[exit];
        to_exit->true_block = cfg->blocks[plan.to[exit]];
        anvil_block_append_prepared(tests[exit], test);
        anvil_block_append_prepared(tests[exit], branch);
        anvil_block_append_prepared(writes[exit], value);
        anvil_block_append_prepared(writes[exit], write);
        anvil_block_append_prepared(writes[exit], to_join);
        anvil_block_append_prepared(joins[exit], to_exit);
    }

    anvil_instr_t *entry_first = func->entry->first;
    anvil_opt_insert_before(entry_first, slot);
    if (flag)
        anvil_opt_insert_before(entry_first, flag);
    anvil_block_t *before = cfg->blocks[preheader];
    anvil_opt_insert_before(before->last, initial);
    anvil_opt_insert_before(before->last, keep);
    if (clear)
        anvil_opt_insert_before(before->last, clear);
    for (size_t index = 0; index < plan.count; index++)
    {
        if (!plan.group[index])
            continue;
        anvil_instr_t *access = plan.accesses[index];
        if (access->op == ANVIL_OP_LOAD)
        {
            access->operands[0] = slot->result;
            continue;
        }
        access->operands[1] = slot->result;
        marks[index]->loc = access->loc;
        if (access->next)
            anvil_opt_insert_before(access->next, marks[index]);
    }
    for (size_t exit = 0; exit < plan.exits; exit++)
    {
        anvil_block_t *source = cfg->blocks[plan.from[exit]], *target = cfg->blocks[plan.to[exit]];
        anvil_func_append_block(func, tests[exit]);
        anvil_func_append_block(func, writes[exit]);
        anvil_func_append_block(func, joins[exit]);
        anvil_opt_redirect_edge(source->last, target, tests[exit]);
        for (anvil_instr_t *phi = target->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
        {
            for (size_t incoming = 0; incoming < phi->num_phi_incoming; incoming++)
            {
                if (phi->phi_blocks[incoming] == source)
                    phi->phi_blocks[incoming] = joins[exit];
            }
        }
    }
    anvil_func_invalidate_cfg(func);
    return ANVIL_PASS_RUN_CHANGED;
}

anvil_pass_result_t anvil_pass_licm(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->parent->ctx;
    anvil_ctx_clear_error(ctx);
    if (func->is_declaration || !func->blocks)
        return ANVIL_PASS_RUN_UNCHANGED;

    bool changed = false;
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    size_t pointer_bits = arch ? arch->ptr_size * 8 : 64;
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    readers_t readers = {.func = func};

rebuild:
    if (!anvil_opt_cfg_build(func, &cfg))
        return ANVIL_PASS_RUN_ERROR;

    if (!anvil_loop_analysis_build(&cfg, &loops))
    {
        anvil_opt_cfg_destroy(&cfg);
        return ANVIL_PASS_RUN_ERROR;
    }

    for (size_t loop = 0; loop < loops.count; loop++)
    {
        size_t preheader = loops.loops[loop].preheader;
        if (preheader == SIZE_MAX)
        {
            /* A preheader only for a loop with something to move
             * (simplify_cfg gives every loop one in the pipeline). */
            promotion_plan plan;
            bool has_root = has_hoistable_root(&cfg, &loops, loop, pointer_bits, &readers);
            readers_drop(&readers);
            if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
            {
                anvil_loop_analysis_destroy(&loops);
                anvil_opt_cfg_destroy(&cfg);
                return ANVIL_PASS_RUN_ERROR;
            }
            if (!has_root && !plan_promotion(&cfg, &loops, loop, &plan))
                continue;

            anvil_block_t *created = anvil_opt_create_preheader(&cfg, &loops, loop);
            anvil_loop_analysis_destroy(&loops);
            anvil_opt_cfg_destroy(&cfg);
            if (!created)
                return ANVIL_PASS_RUN_ERROR;

            changed = true;
            goto rebuild;
        }

        bool moved;
        do
        {
            moved = false;
            for (size_t index = 0; index < cfg.reachable_count; index++)
            {
                size_t block = cfg.rpo[index];
                if (!anvil_loop_contains(&loops, loop, block))
                    continue;

                anvil_instr_t *instr = cfg.blocks[block]->first;
                while (instr)
                {
                    anvil_instr_t *next = instr->next;
                    if (operands_available(&cfg, instr, preheader) && hoistable(&cfg, &loops, loop, instr))
                    {
                        move_before_terminator(instr, cfg.blocks[preheader]);
                        moved = true;
                        changed = true;
                    }
                    else if (split_invariant_index(ctx, &cfg, &loops, loop, preheader, pointer_bits, &readers, instr) ||
                             swap_invariant_index(ctx, &cfg, &loops, loop, preheader, &readers, instr))
                    {
                        /* Another pass over the loop: a GEP seen earlier
                         * may split or swap now, as the sum or the inner
                         * GEP it reads has lost this reader. */
                        moved = true;
                        changed = true;
                    }
                    else if (anvil_ctx_get_last_error(ctx) != ANVIL_OK)
                    {
                        readers_drop(&readers);
                        anvil_loop_analysis_destroy(&loops);
                        anvil_opt_cfg_destroy(&cfg);
                        return ANVIL_PASS_RUN_ERROR;
                    }

                    instr = next;
                }
            }
            readers_drop(&readers);
        } while (moved);

        anvil_pass_result_t promoted = promote_memory(ctx, func, &cfg, &loops, loop, preheader);
        if (promoted != ANVIL_PASS_RUN_UNCHANGED)
        {
            anvil_loop_analysis_destroy(&loops);
            anvil_opt_cfg_destroy(&cfg);
            /* The slots become values now, so an enclosing loop sees the
             * cell's accesses before and after this loop as its own. */
            if (promoted == ANVIL_PASS_RUN_ERROR || anvil_pass_mem2reg(func) == ANVIL_PASS_RUN_ERROR || anvil_pass_copy_prop(func) == ANVIL_PASS_RUN_ERROR)
                return ANVIL_PASS_RUN_ERROR;
            changed = true;
            goto rebuild;
        }
    }

    anvil_loop_analysis_destroy(&loops);
    anvil_opt_cfg_destroy(&cfg);
    return changed ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}
