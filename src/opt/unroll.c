/*
 * ANVIL - Complete unrolling (ANVIL_PASS_UNROLL)
 *
 * A loop whose trip count is a constant, and small, becomes straight code:
 * one copy of its blocks per iteration, the first reading the values that
 * enter the loop and each later one those the previous copy's latch
 * passes back.  The loop leaves from one block, its header or its latch,
 * on a compare of an induction (start, constant step) or of its next
 * value against a limit; the start and the limit fold to constants.  A
 * loop that leaves from its header runs its header once more, last, for
 * the values read after the loop.
 *
 * A loop with loops inside unrolls only when every inner loop unrolls in
 * each copy: their starts and limits fold once the enclosing inductions
 * are the copy's constants (a triangular nest, j from i + 1).  The whole
 * nest must fit UNROLL_GROWTH_LIMIT instructions; the outer loop goes
 * first, and its copies' inner loops, now with constant bounds, follow.
 * Integer operations whose operands are constants in a copy fold while it
 * is made, so that those bounds are constants already.
 */

#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "loop_utils.h"

#include <stdlib.h>

enum { UNROLL_ITERATION_LIMIT = 8, UNROLL_GROWTH_LIMIT = 128, UNROLL_EVAL_DEPTH = 8 };

/* The shape of a loop the pass can unroll. */
typedef struct {
    size_t loop;
    anvil_block_t *header;
    anvil_block_t *latch;
    /* The block whose branch leaves the loop (the header or the latch),
     * the block it leaves to, and the one it stays in by. */
    anvil_block_t *exiting;
    anvil_block_t *exit;
    anvil_block_t *stay;
    bool stays_on_true;
    anvil_instr_t *test;
    /* The induction the test reads: header PHI `iv` (start from outside,
     * `next` from the latch, `step` a constant), read itself or as `next`. */
    anvil_instr_t *iv;
    bool tests_next;
    size_t limit_operand;
    uint64_t step;
} unroll_shape;

/* Constants the enclosing loops' inductions take in one copy. */
typedef struct unroll_env {
    const struct unroll_env *outer;
    const anvil_value_t **phis;
    anvil_value_t **values;
    size_t count;
} unroll_env;

typedef struct {
    anvil_func_t *func;
    anvil_ctx_t *ctx;
    const anvil_opt_cfg_t *cfg;
    const anvil_loop_analysis_t *loops;
} unroll_scope;

static bool compare_induction(anvil_op_t operation, uint64_t value, uint64_t limit, unsigned bits, bool *result)
{
    if (anvil_op_is_signed_compare(operation))
    {
        uint64_t sign = anvil_opt_sign_bit(bits);
        value ^= sign;
        limit ^= sign;
    }

    switch (operation)
    {
        case ANVIL_OP_CMP_LT:
        case ANVIL_OP_CMP_ULT:
            *result = value < limit;
            return true;
        case ANVIL_OP_CMP_LE:
        case ANVIL_OP_CMP_ULE:
            *result = value <= limit;
            return true;
        case ANVIL_OP_CMP_GT:
        case ANVIL_OP_CMP_UGT:
            *result = value > limit;
            return true;
        case ANVIL_OP_CMP_GE:
        case ANVIL_OP_CMP_UGE:
            *result = value >= limit;
            return true;
        case ANVIL_OP_CMP_NE:
            *result = value != limit;
            return true;
        case ANVIL_OP_CMP_EQ:
            *result = value == limit;
            return true;
        default:
            return false;
    }
}

static bool in_loop(const unroll_scope *scope, size_t loop, const anvil_block_t *block)
{
    size_t index = block ? anvil_opt_cfg_index(scope->cfg, block) : SIZE_MAX;
    return index != SIZE_MAX && anvil_loop_contains(scope->loops, loop, index);
}

static anvil_value_t *phi_incoming(const anvil_instr_t *phi, bool from_loop, const unroll_scope *scope, size_t loop)
{
    for (size_t item = 0; item < phi->num_phi_incoming; item++)
    {
        if (in_loop(scope, loop, phi->phi_blocks[item]) == from_loop)
            return phi->operands[item];
    }
    return NULL;
}

/* The constant step of induction `phi` from its next value `updated`: an
 * add or sub of a constant, or that on the value extended and truncated back
 * (a narrow C counter promoted to int), the same modulo the counter's width. */
static bool induction_step(const unroll_scope *scope, size_t loop, const anvil_value_t *phi, const anvil_value_t *updated, uint64_t *increment)
{
    const anvil_instr_t *step = updated && updated->kind == ANVIL_VAL_INSTR ? updated->data.instr : NULL;
    bool truncated = step && step->op == ANVIL_OP_TRUNC && in_loop(scope, loop, step->parent) && step->operands[0]->kind == ANVIL_VAL_INSTR;
    if (truncated)
        step = step->operands[0]->data.instr;
    if (!step || (step->op != ANVIL_OP_ADD && step->op != ANVIL_OP_SUB) || step->num_operands != 2 || !anvil_opt_is_const_int(step->operands[1]) ||
        !in_loop(scope, loop, step->parent))
        return false;
    const anvil_value_t *source = step->operands[0];
    if (truncated && source->kind == ANVIL_VAL_INSTR && (source->data.instr->op == ANVIL_OP_ZEXT || source->data.instr->op == ANVIL_OP_SEXT))
        source = source->data.instr->operands[0];
    if (source != phi)
        return false;
    *increment = (uint64_t)step->operands[1]->data.i;
    if (step->op == ANVIL_OP_SUB)
        *increment = UINT64_C(0) - *increment;
    return true;
}

/* The width of an integer `type` the pass simulates as a counter (0: not
 * one). */
static unsigned counter_bits(anvil_type_t *type)
{
    unsigned bits = anvil_type_is_integer(type) && type->kind != ANVIL_TYPE_I1 ? anvil_type_bit_width(type) : 0;
    return bits <= 64 ? bits : 0;
}

static bool recognize(const unroll_scope *scope, size_t loop, unroll_shape *shape)
{
    const anvil_loop_info_t *info = &scope->loops->loops[loop];
    if (info->latch_count != 1 || info->exit_edge_count != 1)
        return false;

    const anvil_opt_cfg_t *cfg = scope->cfg;
    *shape = (unroll_shape){ .loop = loop, .header = cfg->blocks[info->header] };
    for (size_t edge = cfg->predecessor_offsets[info->header]; edge < cfg->predecessor_offsets[info->header + 1]; edge++)
    {
        if (anvil_loop_contains(scope->loops, loop, cfg->predecessors[edge]))
            shape->latch = cfg->blocks[cfg->predecessors[edge]];
    }

    for (size_t block = 0; block < cfg->count; block++)
    {
        if (!anvil_loop_contains(scope->loops, loop, block))
            continue;
        for (anvil_instr_t *instr = cfg->blocks[block]->first; instr; instr = instr->next)
        {
            if (instr->op == ANVIL_OP_ALLOCA || instr->op == ANVIL_OP_VA_START)
                return false;
        }
        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
        {
            if (!anvil_loop_contains(scope->loops, loop, cfg->successors[edge]))
            {
                shape->exiting = cfg->blocks[block];
                shape->exit = cfg->blocks[cfg->successors[edge]];
            }
        }
    }

    anvil_instr_t *branch = shape->exiting ? shape->exiting->last : NULL;
    if (!shape->latch || (shape->exiting != shape->header && shape->exiting != shape->latch) || !branch || branch->op != ANVIL_OP_BR_COND ||
        branch->true_block == branch->false_block)
        return false;

    shape->stays_on_true = branch->false_block == shape->exit;
    shape->stay = shape->stays_on_true ? branch->true_block : branch->false_block;
    if ((shape->stays_on_true ? branch->true_block : branch->false_block) == shape->exit)
        return false;

    anvil_value_t *condition = branch->operands[0];
    shape->test = condition->kind == ANVIL_VAL_INSTR ? condition->data.instr : NULL;
    if (!shape->test || shape->test->num_operands != 2)
        return false;

    for (anvil_instr_t *phi = shape->header->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
    {
        if (phi->num_phi_incoming != 2)
            return false;
    }

    for (size_t side = 0; side < 2 && !shape->iv; side++)
    {
        anvil_value_t *operand = shape->test->operands[side];
        for (anvil_instr_t *phi = shape->header->first; phi && phi->op == ANVIL_OP_PHI && !shape->iv; phi = phi->next)
        {
            anvil_value_t *next = phi_incoming(phi, true, scope, loop);
            if ((operand != phi->result && operand != next) || !counter_bits(phi->result->type) ||
                !induction_step(scope, loop, phi->result, next, &shape->step))
                continue;
            shape->iv = phi;
            shape->tests_next = operand != phi->result;
            shape->limit_operand = 1 - side;
        }
    }
    return shape->iv && anvil_types_equal(shape->test->operands[0]->type, shape->iv->result->type);
}

static anvil_value_t *env_lookup(const unroll_env *env, const anvil_value_t *value)
{
    for (; env; env = env->outer)
    {
        for (size_t index = 0; index < env->count; index++)
        {
            if (env->phis[index] == value)
                return env->values[index];
        }
    }
    return NULL;
}

/* `value` as a constant once the inductions in `env` are theirs, or NULL. */
static anvil_value_t *evaluate(const unroll_scope *scope, const unroll_env *env, anvil_value_t *value, unsigned depth)
{
    if (!value || anvil_opt_is_const_int(value))
        return value;
    anvil_value_t *bound = env_lookup(env, value);
    if (bound || value->kind != ANVIL_VAL_INSTR || !depth)
        return bound;

    anvil_instr_t *instr = value->data.instr;
    if (instr->op == ANVIL_OP_PHI || (instr->num_operands != 1 && instr->num_operands != 2))
        return NULL;
    anvil_value_t *left = evaluate(scope, env, instr->operands[0], depth - 1);
    anvil_value_t *right = instr->num_operands == 2 ? evaluate(scope, env, instr->operands[1], depth - 1) : NULL;
    if (!left || (instr->num_operands == 2 && !right))
        return NULL;
    return anvil_opt_fold_integer(scope->ctx, instr, left, right);
}

/* How many times the loop's body runs under `env`, at most
 * UNROLL_ITERATION_LIMIT. */
static bool trip_count(const unroll_scope *scope, const unroll_shape *shape, const unroll_env *env, size_t *runs)
{
    anvil_value_t *start = evaluate(scope, env, phi_incoming(shape->iv, false, scope, shape->loop), UNROLL_EVAL_DEPTH);
    anvil_value_t *limit = evaluate(scope, env, shape->test->operands[shape->limit_operand], UNROLL_EVAL_DEPTH);
    if (!start || !limit)
        return false;

    unsigned bits = counter_bits(shape->iv->result->type);
    uint64_t mask = anvil_opt_width_mask(bits);
    uint64_t value = (uint64_t)start->data.i & mask;
    uint64_t bound = (uint64_t)limit->data.i & mask;
    bool latch_test = shape->exiting != shape->header;
    for (size_t iteration = 0; iteration <= UNROLL_ITERATION_LIMIT; iteration++)
    {
        uint64_t tested = shape->tests_next ? (value + shape->step) & mask : value;
        uint64_t left = shape->limit_operand == 1 ? tested : bound;
        uint64_t right = shape->limit_operand == 1 ? bound : tested;
        bool outcome;
        if (!compare_induction(shape->test->op, left, right, bits, &outcome))
            return false;
        if (outcome != shape->stays_on_true)
        {
            *runs = iteration + latch_test;
            return *runs <= UNROLL_ITERATION_LIMIT;
        }
        value = (value + shape->step) & mask;
    }
    return false;
}

/* Instructions a copy of `block` adds: all but PHIs and the terminator, a
 * call to a function whose body the inliner may bring counted as that body
 * (the pipeline inlines after unrolling: a loop of calls unrolled first
 * would grow again with each inlined copy). */
static size_t block_size(const anvil_func_t *func, const anvil_block_t *block)
{
    size_t size = 0;
    for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
    {
        const anvil_func_t *callee = instr->op == ANVIL_OP_CALL ? anvil_instr_direct_callee(instr) : NULL;
        if (instr->op == ANVIL_OP_PHI || instr == block->last)
            continue;
        size++;
        if (!callee || callee == func || !anvil_opt_definition_final(callee))
            continue;
        for (const anvil_block_t *inlined = callee->blocks; inlined && size <= UNROLL_GROWTH_LIMIT; inlined = inlined->next)
        {
            for (const anvil_instr_t *body = inlined->first; body; body = body->next)
                size++;
        }
    }
    return size;
}

/* The instructions the loop's complete unrolling leaves, its inner loops
 * unrolled too, under `env`; SIZE_MAX when some loop does not unroll or
 * the total passes `budget`. */
static size_t nest_size(const unroll_scope *scope, const unroll_shape *shape, const unroll_env *env, size_t budget)
{
    size_t runs;
    if (!trip_count(scope, shape, env, &runs))
        return SIZE_MAX;

    const anvil_opt_cfg_t *cfg = scope->cfg;
    const anvil_loop_analysis_t *loops = scope->loops;
    size_t own = 0;
    for (size_t block = 0; block < cfg->count; block++)
    {
        if (anvil_loop_contains(loops, shape->loop, block) && loops->innermost[block] == shape->loop)
            own += block_size(scope->func, cfg->blocks[block]);
    }

    /* The inductions of the header with a start known under `env`. */
    const anvil_value_t *phis[UNROLL_GROWTH_LIMIT];
    anvil_value_t *values[UNROLL_GROWTH_LIMIT];
    uint64_t steps[UNROLL_GROWTH_LIMIT];
    size_t count = 0;
    for (anvil_instr_t *phi = shape->header->first; phi && phi->op == ANVIL_OP_PHI && count < UNROLL_GROWTH_LIMIT; phi = phi->next)
    {
        anvil_value_t *start = counter_bits(phi->result->type) ? evaluate(scope, env, phi_incoming(phi, false, scope, shape->loop), UNROLL_EVAL_DEPTH) : NULL;
        if (!start || !induction_step(scope, shape->loop, phi->result, phi_incoming(phi, true, scope, shape->loop), &steps[count]))
            continue;
        phis[count] = phi->result;
        values[count++] = start;
    }

    size_t total = shape->exiting == shape->header ? block_size(scope->func, shape->header) : 0;
    for (size_t iteration = 0; iteration < runs; iteration++)
    {
        unroll_env inner = { .outer = env, .phis = phis, .values = values, .count = count };
        total += own;
        for (size_t child = 0; child < loops->count && total <= budget; child++)
        {
            unroll_shape nested;
            if (loops->loops[child].parent != shape->loop)
                continue;
            if (!recognize(scope, child, &nested))
                return SIZE_MAX;
            size_t size = nest_size(scope, &nested, &inner, budget - total);
            if (size == SIZE_MAX)
                return SIZE_MAX;
            total += size;
        }
        if (total > budget)
            return SIZE_MAX;
        for (size_t index = 0; index < count; index++)
        {
            unsigned bits = counter_bits(phis[index]->type);
            uint64_t next = ((uint64_t)values[index]->data.i + steps[index]) & anvil_opt_width_mask(bits);
            values[index] = anvil_opt_make_const_int(scope->ctx, phis[index]->type, (int64_t)next);
            if (!values[index])
                return SIZE_MAX;
        }
    }
    return total;
}

/* The loop's blocks and instructions, and what each copy has for them. */
typedef struct {
    uint32_t id;
    size_t index;
} unroll_key;

typedef struct {
    const unroll_scope *scope;
    const unroll_shape *shape;
    /* The loop's blocks in reverse postorder (the header first). */
    anvil_block_t **blocks;
    size_t block_count;
    /* Their instructions, block by block; first[b] is block b's first. */
    anvil_instr_t **instrs;
    size_t *first;
    size_t count;
    /* The instructions with a result, ordered by its id. */
    unroll_key *keys;
    size_t key_count;
    /* Copies 0 to copies - 1, each copy's value for instruction i
     * (values[k * count + i]) and its blocks (copy_blocks[k * block_count
     * + b], NULL where the copy has no such block). */
    size_t copies;
    anvil_value_t **values;
    anvil_block_t **copy_blocks;
} unroll_region;

static int compare_keys(const void *left, const void *right)
{
    const unroll_key *a = left, *b = right;
    return a->id < b->id ? -1 : a->id > b->id;
}

static size_t region_index(const unroll_region *region, const anvil_value_t *value)
{
    if (!value || value->kind != ANVIL_VAL_INSTR)
        return SIZE_MAX;
    unroll_key key = { .id = value->id };
    const unroll_key *found = bsearch(&key, region->keys, region->key_count, sizeof(*region->keys), compare_keys);
    return found && region->instrs[found->index]->result == value ? found->index : SIZE_MAX;
}

static size_t region_block(const unroll_region *region, const anvil_block_t *block)
{
    for (size_t index = 0; index < region->block_count; index++)
    {
        if (region->blocks[index] == block)
            return index;
    }
    return SIZE_MAX;
}

/* What copy `copy` reads for `value` (NULL: not made in that copy). */
static anvil_value_t *mapped(const unroll_region *region, size_t copy, anvil_value_t *value)
{
    size_t index = region_index(region, value);
    return index == SIZE_MAX ? value : region->values[copy * region->count + index];
}

/* Copy `copy`'s block for `block` (NULL: the copy has none); a block
 * outside the loop stays. */
static anvil_block_t *mapped_block(const unroll_region *region, size_t copy, anvil_block_t *block)
{
    size_t index = block ? region_block(region, block) : SIZE_MAX;
    if (index == SIZE_MAX)
        return block;
    return copy < region->copies ? region->copy_blocks[copy * region->block_count + index] : NULL;
}

/* Where an edge of copy `copy` to `target` leads: back to the header is
 * to the next copy's. */
static anvil_block_t *mapped_target(const unroll_region *region, size_t copy, anvil_block_t *target)
{
    return mapped_block(region, target == region->shape->header ? copy + 1 : copy, target);
}

static void destroy_region(unroll_region *region)
{
    free(region->blocks);
    free(region->instrs);
    free(region->first);
    free(region->keys);
    free(region->values);
    free(region->copy_blocks);
}

/* Lists the loop's blocks and instructions. */
static bool collect_region(unroll_region *region)
{
    const unroll_scope *scope = region->scope;
    const anvil_opt_cfg_t *cfg = scope->cfg;
    size_t loop = region->shape->loop;
    region->blocks = anvil_ctx_calloc(scope->ctx, scope->loops->loops[loop].member_count, sizeof(*region->blocks));
    if (!region->blocks)
        return false;
    for (size_t rank = 0; rank < cfg->reachable_count; rank++)
    {
        if (anvil_loop_contains(scope->loops, loop, cfg->rpo[rank]))
            region->blocks[region->block_count++] = cfg->blocks[cfg->rpo[rank]];
    }

    for (size_t block = 0; block < region->block_count; block++)
        for (anvil_instr_t *instr = region->blocks[block]->first; instr; instr = instr->next)
            region->count++;
    region->instrs = anvil_ctx_calloc(scope->ctx, region->count, sizeof(*region->instrs));
    region->first = anvil_ctx_calloc(scope->ctx, region->block_count + 1, sizeof(*region->first));
    region->keys = anvil_ctx_calloc(scope->ctx, region->count, sizeof(*region->keys));
    if (!region->instrs || !region->first || !region->keys)
        return false;
    size_t index = 0;
    for (size_t block = 0; block < region->block_count; block++)
    {
        region->first[block] = index;
        for (anvil_instr_t *instr = region->blocks[block]->first; instr; instr = instr->next)
        {
            if (instr->result)
                region->keys[region->key_count++] = (unroll_key){ .id = instr->result->id, .index = index };
            region->instrs[index++] = instr;
        }
    }
    region->first[region->block_count] = index;
    qsort(region->keys, region->key_count, sizeof(*region->keys), compare_keys);
    return true;
}

/* Whether every value read after the loop is one the last copy makes:
 * the header's when the loop leaves from it (that copy is the header
 * alone); SSA guarantees it, the check keeps a malformed loop intact. */
static bool read_after_from_last(const unroll_region *region)
{
    if (region->shape->exiting != region->shape->header)
        return true;
    for (anvil_block_t *block = region->scope->func->blocks; block; block = block->next)
    {
        if (in_loop(region->scope, region->shape->loop, block))
            continue;
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
        {
            for (size_t operand = 0; operand < instr->num_operands; operand++)
            {
                size_t index = region_index(region, instr->operands[operand]);
                if (index != SIZE_MAX && region->instrs[index]->parent != region->shape->header)
                    return false;
            }
        }
    }
    return true;
}

/* A copy of terminator `original` for copy `copy`, its targets mapped. */
static anvil_instr_t *copy_terminator(const unroll_region *region, size_t copy, const anvil_instr_t *original)
{
    anvil_ctx_t *ctx = region->scope->ctx;
    anvil_instr_t *made = anvil_instr_create(ctx, original->op, ctx->type_void, NULL);
    if (!made || !anvil_instr_reserve_operands(made, original->num_operands) || !anvil_instr_copy_attributes(made, original))
        return NULL;
    made->num_operands = original->num_operands;
    for (size_t operand = 0; operand < original->num_operands; operand++)
    {
        made->operands[operand] = mapped(region, copy, original->operands[operand]);
        if (!made->operands[operand])
            return NULL;
    }
    made->true_block = mapped_target(region, copy, original->true_block);
    made->false_block = mapped_target(region, copy, original->false_block);
    if ((original->true_block && !made->true_block) || (original->false_block && !made->false_block))
        return NULL;
    if (original->num_switch_cases)
    {
        made->switch_blocks = anvil_ctx_calloc(ctx, original->num_switch_cases, sizeof(*made->switch_blocks));
        if (!made->switch_blocks)
            return NULL;
        made->num_switch_cases = original->num_switch_cases;
        made->switch_capacity = original->num_switch_cases;
        for (size_t entry = 0; entry < original->num_switch_cases; entry++)
        {
            made->switch_blocks[entry] = mapped_target(region, copy, original->switch_blocks[entry]);
            if (!made->switch_blocks[entry])
                return NULL;
        }
    }
    return made;
}

/* Copy `copy`'s blocks and instructions, prepared outside the function.
 * Its header's PHIs become the values entering it; an integer operation
 * of constants folds. */
static bool make_copy(unroll_region *region, size_t copy, bool header_only)
{
    const unroll_scope *scope = region->scope;
    const unroll_shape *shape = region->shape;
    anvil_ctx_t *ctx = scope->ctx;
    anvil_value_t **values = &region->values[copy * region->count];
    anvil_block_t **blocks = &region->copy_blocks[copy * region->block_count];
    for (size_t block = 0; block < region->block_count && (!header_only || block == 0); block++)
    {
        anvil_block_t *original = region->blocks[block];
        blocks[block] = anvil_block_prepare(scope->func, original->name ? original->name : "unroll");
        if (!blocks[block])
            return false;
        blocks[block]->cold = original->cold;
        blocks[block]->vectorized = original->vectorized;
        blocks[block]->unrolled = original->unrolled;
        for (size_t index = region->first[block]; index < region->first[block + 1]; index++)
        {
            anvil_instr_t *instr = region->instrs[index];
            if (instr == original->last)
                continue;
            if (original == shape->header && instr->op == ANVIL_OP_PHI)
            {
                anvil_value_t *entering = phi_incoming(instr, copy != 0, scope, shape->loop);
                values[index] = copy ? mapped(region, copy - 1, entering) : entering;
                if (!values[index])
                    return false;
                continue;
            }
            if (instr->op == ANVIL_OP_PHI)
            {
                anvil_instr_t *phi = anvil_opt_make_phi(ctx, instr->result->type, instr->num_phi_incoming, instr->result->name);
                if (!phi)
                    return false;
                anvil_block_append_prepared(blocks[block], phi);
                values[index] = phi->result;
                continue;
            }

            if (instr->result && (instr->num_operands == 1 || instr->num_operands == 2))
            {
                anvil_value_t *left = mapped(region, copy, instr->operands[0]);
                anvil_value_t *right = instr->num_operands == 2 ? mapped(region, copy, instr->operands[1]) : NULL;
                bool constants = left && anvil_opt_is_const_int(left) && (instr->num_operands == 1 || (right && anvil_opt_is_const_int(right)));
                anvil_value_t *folded = constants ? anvil_opt_fold_integer(ctx, instr, left, right) : NULL;
                if (folded)
                {
                    values[index] = folded;
                    continue;
                }
            }

            anvil_type_t *type = instr->result ? instr->result->type : ctx->type_void;
            anvil_instr_t *made = anvil_instr_create(ctx, instr->op, type, instr->result ? instr->result->name : NULL);
            if (!made || !anvil_instr_reserve_operands(made, instr->num_operands) || !anvil_instr_copy_attributes(made, instr))
                return false;
            made->num_operands = instr->num_operands;
            for (size_t operand = 0; operand < instr->num_operands; operand++)
            {
                made->operands[operand] = mapped(region, copy, instr->operands[operand]);
                if (!made->operands[operand])
                    return false;
            }
            anvil_block_append_prepared(blocks[block], made);
            values[index] = made->result;
        }
    }
    return true;
}

/* The PHIs and terminators of copy `copy`, once every copy exists.  Every
 * copy but the last stays in the loop: the exiting block's goes on, the
 * last's leaves to the exit. */
static bool finish_copy(unroll_region *region, size_t copy)
{
    const unroll_shape *shape = region->shape;
    anvil_ctx_t *ctx = region->scope->ctx;
    anvil_block_t **blocks = &region->copy_blocks[copy * region->block_count];
    bool stays = copy + 1 < region->copies;
    for (size_t block = 0; block < region->block_count; block++)
    {
        if (!blocks[block])
            continue;
        anvil_block_t *original = region->blocks[block];
        anvil_instr_t *phi = blocks[block]->first;
        for (size_t index = region->first[block]; index < region->first[block + 1]; index++)
        {
            anvil_instr_t *instr = region->instrs[index];
            if (instr->op != ANVIL_OP_PHI || original == shape->header)
                continue;
            for (size_t item = 0; item < instr->num_phi_incoming; item++)
            {
                anvil_value_t *value = mapped(region, copy, instr->operands[item]);
                anvil_block_t *from = mapped_block(region, copy, instr->phi_blocks[item]);
                if (!value || !from)
                    return false;
                anvil_opt_phi_append(phi, value, from);
            }
            phi = phi->next;
        }

        anvil_instr_t *terminator;
        if (original == shape->exiting)
        {
            terminator = anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL);
            if (terminator)
                terminator->true_block = stays ? mapped_target(region, copy, shape->stay) : shape->exit;
            if (terminator && !terminator->true_block)
                return false;
        }
        else
            terminator = copy_terminator(region, copy, original->last);
        if (!terminator)
            return false;
        anvil_block_append_prepared(blocks[block], terminator);
    }
    return true;
}

/* Replaces the loop by `runs` copies (and, leaving from the header, the
 * header once more); everything is allocated before the function
 * changes.  *expanded is false when the loop stays. */
static bool expand(const unroll_scope *scope, const unroll_shape *shape, size_t runs, bool *expanded)
{
    anvil_ctx_t *ctx = scope->ctx;
    anvil_func_t *func = scope->func;
    unroll_region region = { .scope = scope, .shape = shape };
    bool header_exit = shape->exiting == shape->header;
    region.copies = runs + header_exit;
    bool success = false;
    *expanded = false;
    if (!collect_region(&region))
        goto done;
    success = true;
    if (!read_after_from_last(&region))
        goto done;
    success = false;
    region.values = anvil_ctx_calloc(ctx, region.copies * region.count, sizeof(*region.values));
    region.copy_blocks = anvil_ctx_calloc(ctx, region.copies * region.block_count, sizeof(*region.copy_blocks));
    if (!region.values || !region.copy_blocks)
        goto done;
    for (size_t copy = 0; copy < region.copies; copy++)
    {
        if (!make_copy(&region, copy, header_exit && copy == runs))
            goto done;
    }
    for (size_t copy = 0; copy < region.copies; copy++)
    {
        if (!finish_copy(&region, copy))
            goto done;
    }

    /* The copies follow the preheader; the exit's PHIs and every reader
     * after the loop take the last copy's values. */
    size_t last = region.copies - 1;
    anvil_block_t *preheader = scope->cfg->blocks[scope->loops->loops[shape->loop].preheader];
    anvil_opt_redirect_edge(preheader->last, shape->header, region.copy_blocks[0]);
    anvil_block_t *anchor = preheader;
    for (size_t copy = 0; copy < region.copies; copy++)
    {
        for (size_t block = 0; block < region.block_count; block++)
        {
            anvil_block_t *made = region.copy_blocks[copy * region.block_count + block];
            if (!made)
                continue;
            anvil_func_insert_block_after(func, anchor, made);
            anchor = made;
        }
    }
    anvil_block_t *exiting = region.copy_blocks[last * region.block_count + region_block(&region, shape->exiting)];
    for (anvil_instr_t *phi = shape->exit->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
    {
        for (size_t item = 0; item < phi->num_phi_incoming; item++)
        {
            if (phi->phi_blocks[item] == shape->exiting)
                phi->phi_blocks[item] = exiting;
        }
    }
    for (anvil_block_t *block = func->blocks; block; block = block->next)
    {
        if (in_loop(scope, shape->loop, block))
            continue;
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next)
        {
            for (size_t operand = 0; operand < instr->num_operands; operand++)
            {
                size_t index = region_index(&region, instr->operands[operand]);
                if (index != SIZE_MAX)
                    instr->operands[operand] = region.values[last * region.count + index];
            }
        }
    }
    for (size_t block = 0; block < region.block_count; block++)
        anvil_func_unlink_block(func, region.blocks[block]);
    anvil_func_invalidate_cfg(func);
    *expanded = true;
    success = true;

done:
    destroy_region(&region);
    return success;
}

anvil_pass_result_t anvil_pass_unroll(anvil_func_t *func)
{
    if (!func || !func->parent)
        return ANVIL_PASS_RUN_ERROR;

    anvil_ctx_t *ctx = func->owner_ctx;
    anvil_ctx_clear_error(ctx);
    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    for (;;)
    {
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t loops;
        if (!anvil_opt_cfg_build(func, &cfg))
            return ANVIL_PASS_RUN_ERROR;
        if (!anvil_loop_analysis_build(&cfg, &loops))
        {
            anvil_opt_cfg_destroy(&cfg);
            return ANVIL_PASS_RUN_ERROR;
        }

        unroll_scope scope = { .func = func, .ctx = ctx, .cfg = &cfg, .loops = &loops };
        bool changed = false, failed = false;
        /* Loops come outer first: a nest unrolls from the outside in. */
        for (size_t loop = 0; loop < loops.count && !changed && !failed; loop++)
        {
            unroll_shape shape;
            size_t runs;
            if (!recognize(&scope, loop, &shape) || nest_size(&scope, &shape, NULL, UNROLL_GROWTH_LIMIT) == SIZE_MAX ||
                !trip_count(&scope, &shape, NULL, &runs))
            {
                failed = ctx->last_error == ANVIL_ERR_NOMEM;
                continue;
            }
            if (loops.loops[loop].preheader == SIZE_MAX)
            {
                failed = !anvil_opt_create_preheader(&cfg, &loops, loop);
                changed = !failed;
                continue;
            }
            failed = !expand(&scope, &shape, runs, &changed);
        }

        anvil_loop_analysis_destroy(&loops);
        anvil_opt_cfg_destroy(&cfg);
        if (failed)
            return ANVIL_PASS_RUN_ERROR;
        if (!changed)
            return result;
        result = ANVIL_PASS_RUN_CHANGED;
    }
}
