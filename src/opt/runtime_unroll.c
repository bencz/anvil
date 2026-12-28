/*
 * ANVIL - Runtime unrolling of small counted loops (ANVIL_PASS_RUNTIME_UNROLL)
 *
 * A loop of a header and a body whose header tests a counter i (an integer
 * PHI of 32 or 64 bits stepped by 1 or -1) against a limit n defined before
 * the loop (i != n; i < n or i <= n stepping up; i > n or i >= n stepping
 * down; signed or unsigned, in either operand order and branch polarity),
 * with a small body and no calls, gets in front of it a loop running U
 * copies of the body per test, U following the CPU's unroll policy for the
 * body's cost (anvil_opt_unroll_factor).  The trip count, computed once in
 * the counter's width (n - i0, or i0 - n stepping down; one more for <= and
 * >=; zero when the loop is not entered), sends fewer than U iterations
 * straight to the original loop, so a short loop pays a compare and a
 * branch; otherwise the copies run trips >> log2(U) times and the original
 * loop the rest.  Each copy reads the loop-carried values the previous copy
 * produced; a value stepped by a constant c is v + k*c in copy k (one step
 * per test for the late passes: streams with offsets, the counter).  The
 * loop is left alone when the values the copies keep would not fit the
 * target's registers (fits_registers).
 */

#include "anvil/anvil_internal.h"
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "loop_utils.h"

#include <stdint.h>
#include <stdlib.h>

/* RU_SETUP_LIMIT: the instructions placed in a block ahead of the loops:
 * eight for the trip count, its test and the rounds, three for each
 * value's closed form.
 * RU_TEMPS: the values a copy keeps live at once besides the carried ones
 * and the invariants.  RU_HOIST_DEPTH: the instructions deep hoistable
 * follows.
 * RU_STEP_BITS and RU_SCALE_BITS: a stepped value's step lies within
 * 2^RU_STEP_BITS, an affine scale (and a factor making one) within
 * 2^RU_SCALE_BITS, so a copy's offset scale * step * copy stays within
 * int64_t for every factor up to ANVIL_OPT_UNROLL_FACTOR_LIMIT. */
enum { RU_BODY_LIMIT = 16, RU_PHI_LIMIT = 8, RU_SETUP_LIMIT = 8 + 3 * RU_PHI_LIMIT, RU_TEMPS = 2, RU_HOIST_DEPTH = 4 };
enum { RU_STEP_BITS = 40, RU_SCALE_BITS = 16 };
_Static_assert((INT64_MAX >> (RU_STEP_BITS + RU_SCALE_BITS)) >= ANVIL_OPT_UNROLL_FACTOR_LIMIT, "a copy's offset fits int64_t");

static bool within_bits(int64_t value, unsigned bits)
{
    return value > -(INT64_C(1) << bits) && value < (INT64_C(1) << bits);
}

typedef struct {
    anvil_block_t *header, *body, *preheader;
    anvil_instr_t *phis[RU_PHI_LIMIT];
    anvil_value_t *starts[RU_PHI_LIMIT], *nexts[RU_PHI_LIMIT];
    int64_t steps[RU_PHI_LIMIT];
    bool stepped[RU_PHI_LIMIT];
    size_t num_phis, counter;
    /* The loop stays while phis[counter] `stay` limit. */
    anvil_op_t stay;
    anvil_value_t *limit;
    /* The stepped values enter the remainder in closed form, computed
     * before the trip test (closed) or after it (streamed); see unroll. */
    bool closed, streamed;
    anvil_instr_t *instrs[RU_BODY_LIMIT];
    size_t count;
    /* instrs[i] is scales[i] * phis[bases[i]] plus what the copies share
     * (bases[i] SIZE_MAX: no such form, see find_affine). */
    size_t bases[RU_BODY_LIMIT];
    int64_t scales[RU_BODY_LIMIT];
} ru_plan;

/* The constant c of `next` = phi + c (or phi - c), within 2^RU_STEP_BITS; false
 * otherwise. */
static bool constant_step(const anvil_instr_t *phi, const anvil_value_t *next, int64_t *step)
{
    if (next->kind != ANVIL_VAL_INSTR || !next->data.instr)
        return false;
    *step = anvil_opt_constant_step(next->data.instr, phi->result);
    return *step != 0 && within_bits(*step, RU_STEP_BITS);
}

/* Whether a loop staying while `counter op limit`, the counter stepped by
 * `step`, runs a trip count the pass computes. */
static bool counted_compare(anvil_op_t op, int64_t step)
{
    switch (op) {
    case ANVIL_OP_CMP_NE:
        return true;
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_ULT:
    case ANVIL_OP_CMP_LE:
    case ANVIL_OP_CMP_ULE:
        return step == 1;
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_UGT:
    case ANVIL_OP_CMP_GE:
    case ANVIL_OP_CMP_UGE:
        return step == -1;
    default:
        return false;
    }
}

static bool vector_typed(const anvil_value_t *value)
{
    return value && value->type && value->type->kind == ANVIL_TYPE_VECTOR;
}

/* The header's test (see the file's header), as the compare under which
 * the loop stays with the counter first. */
static bool counted_test(ru_plan *plan, const anvil_instr_t *test, const anvil_instr_t *branch)
{
    if (!test || test->next != branch || test->num_operands != 2 || branch->operands[0] != test->result)
        return false;
    plan->counter = SIZE_MAX;
    size_t side = 0;
    for (size_t p = 0; p < plan->num_phis && plan->counter == SIZE_MAX; p++) {
        unsigned bits = anvil_type_bit_width(plan->phis[p]->result->type);
        if (!plan->stepped[p] || (bits != 32 && bits != 64) || (plan->steps[p] != 1 && plan->steps[p] != -1))
            continue;
        for (size_t s = 0; s < 2 && plan->counter == SIZE_MAX; s++) {
            if (test->operands[s] == plan->phis[p]->result) {
                plan->counter = p;
                side = s;
            }
        }
    }
    if (plan->counter == SIZE_MAX)
        return false;
    anvil_op_t stay = test->op;
    anvil_fcmp_pred_t predicate;
    if ((side && (stay = anvil_op_swapped_compare(stay)) == ANVIL_OP_NOP) ||
        (branch->true_block != plan->body && !anvil_opt_inverse_compare(stay, ANVIL_FCMP_FALSE, &stay, &predicate)))
        return false;
    anvil_value_t *limit = test->operands[1 - side];
    if (limit->kind == ANVIL_VAL_INSTR && (limit->data.instr->parent == plan->header || limit->data.instr->parent == plan->body))
        return false;
    plan->limit = limit;
    plan->stay = stay;
    return anvil_types_equal(limit->type, plan->phis[plan->counter]->result->type) && counted_compare(stay, plan->steps[plan->counter]);
}

/* Whether an instruction of the loop (a header PHI, the test, the body)
 * reads `value`, the only readers a body value has: the body does not
 * dominate the exit. */
static bool read_in_loop(const ru_plan *plan, const anvil_value_t *value)
{
    const anvil_block_t *blocks[] = {plan->header, plan->body};
    for (size_t b = 0; b < 2; b++) {
        for (const anvil_instr_t *instr = blocks[b]->first; instr; instr = instr->next) {
            for (size_t o = 0; o < instr->num_operands; o++) {
                if (instr->operands[o] == value)
                    return true;
            }
        }
    }
    return false;
}

static bool recognize(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, ru_plan *plan)
{
    const anvil_loop_info_t *info = &loops->loops[loop];
    if (info->latch_count != 1 || info->preheader == SIZE_MAX)
        return false;
    anvil_block_t *header = cfg->blocks[info->header], *body = NULL;
    size_t members = 0;
    for (size_t b = 0; b < cfg->count; b++) {
        if (!anvil_loop_contains(loops, loop, b))
            continue;
        members++;
        if (cfg->blocks[b] != header)
            body = cfg->blocks[b];
    }
    anvil_block_t *preheader = cfg->blocks[info->preheader];
    anvil_instr_t *branch = header->last;
    if (members != 2 || !body || header->vectorized || header->remainder_trips || header->unrolled || !preheader->last || preheader->last->op != ANVIL_OP_BR ||
        preheader->last->true_block != header || !branch || branch->op != ANVIL_OP_BR_COND || branch->true_block == branch->false_block ||
        (branch->true_block != body && branch->false_block != body) || !body->last || body->last->op != ANVIL_OP_BR || body->last->true_block != header)
        return false;
    plan->header = header;
    plan->body = body;
    plan->preheader = preheader;

    /* Header: PHIs, the test, the branch. */
    anvil_instr_t *instr = header->first;
    plan->num_phis = 0;
    for (; instr && instr->op == ANVIL_OP_PHI; instr = instr->next) {
        if (plan->num_phis == RU_PHI_LIMIT || instr->num_phi_incoming != 2 || !instr->result || vector_typed(instr->result))
            return false;
        size_t at = plan->num_phis++;
        plan->phis[at] = instr;
        plan->starts[at] = plan->nexts[at] = NULL;
        for (size_t item = 0; item < 2; item++) {
            if (instr->phi_blocks[item] == preheader)
                plan->starts[at] = instr->operands[item];
            else if (instr->phi_blocks[item] == body)
                plan->nexts[at] = instr->operands[item];
        }
        if (!plan->starts[at] || !plan->nexts[at])
            return false;
        plan->stepped[at] = anvil_type_is_integer(instr->result->type) && constant_step(instr, plan->nexts[at], &plan->steps[at]);
    }
    if (!counted_test(plan, instr, branch))
        return false;

    /* Body: a few scalar instructions, no PHI or call; the test's value
     * does not reach the copies' loop. */
    const anvil_value_t *tested = instr->result;
    plan->count = 0;
    for (instr = body->first; instr && instr != body->last; instr = instr->next) {
        if (plan->count == RU_BODY_LIMIT || instr->op == ANVIL_OP_PHI || instr->op == ANVIL_OP_CALL || vector_typed(instr->result))
            return false;
        for (size_t o = 0; o < instr->num_operands; o++) {
            if (vector_typed(instr->operands[o]) || instr->operands[o] == tested)
                return false;
        }
        plan->instrs[plan->count++] = instr;
    }
    /* A settled body: an instruction nothing reads would be copied U times
     * for DCE to remove, and it may keep the loop from a form the earlier
     * loop passes give it once it is gone (a counter left only indexing
     * addresses counts to zero first). */
    for (size_t i = 0; i < plan->count; i++) {
        if (plan->instrs[i]->result && anvil_opt_pure(plan->instrs[i]) && !read_in_loop(plan, plan->instrs[i]->result))
            return false;
    }
    return plan->count > 0;
}

/* The term `value` adds to an affine form: *base the stepped PHI it
 * scales (SIZE_MAX: none, the value is the same in every copy) and *scale
 * the factor; false when the value differs between copies otherwise. */
static bool affine_term(const ru_plan *plan, size_t before, const anvil_value_t *value, size_t *base, int64_t *scale)
{
    *base = SIZE_MAX;
    *scale = 0;
    for (size_t p = 0; p < plan->num_phis; p++) {
        if (value == plan->phis[p]->result) {
            *base = p;
            *scale = 1;
            return plan->stepped[p];
        }
    }
    if (value->kind == ANVIL_VAL_INSTR && value->data.instr->parent == plan->header)
        return false;
    for (size_t i = 0; i < before; i++) {
        if (value == plan->instrs[i]->result) {
            *base = plan->bases[i];
            *scale = plan->scales[i];
            return plan->bases[i] != SIZE_MAX || plan->scales[i] == 0;
        }
    }
    return true;
}

/* Which body instructions are affine in one stepped value v (see ru_plan):
 * sums, differences, products and left shifts by constants of v and of
 * values the copies share, and addresses `gep T b, x` with b shared and x
 * such a form, of the pointer's width (the GEP extends a narrower index,
 * which a wrap would make another address).  Copy k then takes copy 0's
 * value plus scale * k*c, an address as copy 0's plus that many elements:
 * modular arithmetic makes both exact.  A pure instruction of shared
 * values only is marked so (scale 0), and copied. */
static void find_affine(ru_plan *plan, unsigned pointer_bits)
{
    for (size_t i = 0; i < plan->count; i++) {
        const anvil_instr_t *instr = plan->instrs[i];
        plan->bases[i] = SIZE_MAX;
        plan->scales[i] = -1;
        size_t left_base = SIZE_MAX, right_base = SIZE_MAX;
        int64_t left = 0, right = 0;
        if (!instr->result || !anvil_opt_pure(instr) || instr->num_operands != 2 || !affine_term(plan, i, instr->operands[0], &left_base, &left) ||
            !affine_term(plan, i, instr->operands[1], &right_base, &right) || (left_base != SIZE_MAX && right_base != SIZE_MAX && left_base != right_base))
            continue;
        size_t base = left_base != SIZE_MAX ? left_base : right_base;
        int64_t scale;
        switch (instr->op) {
        case ANVIL_OP_ADD:
            scale = left + right;
            break;
        case ANVIL_OP_SUB:
            scale = left - right;
            break;
        case ANVIL_OP_MUL: {
            const anvil_value_t *factor = anvil_opt_is_const_int(instr->operands[1]) ? instr->operands[1]
                                        : anvil_opt_is_const_int(instr->operands[0]) ? instr->operands[0] : NULL;
            if (base == SIZE_MAX)
                scale = 0;
            else if (factor && within_bits(factor->data.i, RU_SCALE_BITS))
                scale = (left + right) * factor->data.i;
            else
                continue;
            break;
        }
        case ANVIL_OP_SHL:
            /* A shift of RU_SCALE_BITS or more scales v past the bound. */
            if (!anvil_opt_speculatable(instr) || right_base != SIZE_MAX || (left != 0 && instr->operands[1]->data.i >= RU_SCALE_BITS))
                continue;
            scale = left ? left * (INT64_C(1) << instr->operands[1]->data.i) : 0;
            break;
        case ANVIL_OP_GEP:
            if (left_base != SIZE_MAX || left != 0 || !instr->aux_type || (right != 0 && anvil_type_bit_width(instr->operands[1]->type) != pointer_bits))
                continue;
            scale = right;
            break;
        default:
            continue;
        }
        if (within_bits(scale, RU_SCALE_BITS)) {
            plan->bases[i] = scale ? base : SIZE_MAX;
            plan->scales[i] = scale;
        }
    }
}

/* The instructions a body copy costs: address arithmetic and conversions
 * mostly fold into their readers, the counter's step is loop control. */
static unsigned body_cost(const ru_plan *plan)
{
    unsigned cost = 0;
    for (size_t i = 0; i < plan->count; i++) {
        const anvil_instr_t *instr = plan->instrs[i];
        bool folds = instr->op == ANVIL_OP_GEP || instr->op == ANVIL_OP_ZEXT || instr->op == ANVIL_OP_SEXT || instr->op == ANVIL_OP_TRUNC ||
                     instr->op == ANVIL_OP_BITCAST;
        cost += !folds && instr->result != plan->nexts[plan->counter];
    }
    return cost;
}

/* The trip count when the start and the limit are constants. */
static bool constant_trips(const ru_plan *plan, uint64_t *trips)
{
    const anvil_value_t *start = plan->starts[plan->counter], *limit = plan->limit;
    if (!anvil_opt_is_const_int(start) || !anvil_opt_is_const_int(limit))
        return false;
    unsigned bits = anvil_type_bit_width(start->type);
    uint64_t mask = anvil_opt_width_mask(bits);
    bool up = plan->steps[plan->counter] > 0;
    uint64_t low = (uint64_t)(up ? start : limit)->data.i & mask, high = (uint64_t)(up ? limit : start)->data.i & mask;
    uint64_t difference = (high - low) & mask;
    if (anvil_op_is_signed_compare(plan->stay)) {
        low ^= anvil_opt_sign_bit(bits);
        high ^= anvil_opt_sign_bit(bits);
    }
    if (plan->stay == ANVIL_OP_CMP_NE)
        *trips = difference;
    else if (anvil_op_holds_for_equal(plan->stay))
        *trips = low <= high ? (difference + 1) & mask : 0;
    else
        *trips = low < high ? difference : 0;
    return true;
}

/* The values counted against the target's registers, each once. */
typedef struct {
    anvil_ctx_t *ctx;
    const anvil_value_t **listed;
    size_t count, capacity;
    unsigned general, vector;
} ru_pressure;

/* The general registers a value of `type` takes: one, or one per word for
 * an integer wider than the target's registers (anvil_arch_info_t.word_size). */
static unsigned general_registers(anvil_ctx_t *ctx, anvil_type_t *type)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    size_t word = arch ? (size_t)arch->word_size : 0, size = type && anvil_type_is_integer(type) ? anvil_type_size(type) : 0;
    return word && size > word ? (unsigned)((size + word - 1) / word) : 1;
}

/* Counts `value` (NULL: a value of its own, in `own` general registers);
 * false once a register file is exceeded. */
static bool take_register(ru_pressure *pressure, const anvil_value_t *value, unsigned own)
{
    for (size_t index = 0; value && index < pressure->count; index++) {
        if (pressure->listed[index] == value)
            return true;
    }
    if (value && pressure->count < pressure->capacity)
        pressure->listed[pressure->count++] = value;
    if (value && value->type && (value->type->kind == ANVIL_TYPE_F32 || value->type->kind == ANVIL_TYPE_F64))
        pressure->vector++;
    else
        pressure->general += value ? general_registers(pressure->ctx, value->type) : own;
    return pressure->general <= anvil_ctx_register_count(pressure->ctx, ANVIL_REGISTERS_GENERAL) &&
           pressure->vector <= anvil_ctx_register_count(pressure->ctx, ANVIL_REGISTERS_VECTOR);
}

static bool invariant_in(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_value_t *value)
{
    return value->kind != ANVIL_VAL_INSTR || !anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, value->data.instr->parent));
}

/* Whether `value` is invariant in `loop` once LICM has run: defined
 * outside it, or computed there by speculatable instructions from such
 * values (a pass placed it in the loop's preheader). */
static bool hoistable(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_value_t *value, unsigned depth)
{
    if (invariant_in(cfg, loops, loop, value))
        return true;
    const anvil_instr_t *instr = value->data.instr;
    if (!depth || !anvil_opt_speculatable(instr))
        return false;
    for (size_t o = 0; o < instr->num_operands; o++) {
        if (!hoistable(cfg, loops, loop, instr->operands[o], depth - 1))
            return false;
    }
    return true;
}

/* A value held in a register that the loop does not define. */
static bool defined_outside(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_value_t *value)
{
    return (value->kind == ANVIL_VAL_PARAM || value->kind == ANVIL_VAL_INSTR) && invariant_in(cfg, loops, loop, value);
}

/* Whether the values the unrolled loop keeps fit the target's registers
 * (P17): the carried ones and the copies' counter, RU_TEMPS of a copy's
 * own (as wide as the body's widest value), the invariants the loop reads,
 * and the values live across the loop, an integer wider than the
 * registers counting one per word.
 * Those are defined in a block D that dominates it (a parameter: in the
 * entry) and read at a block U (a PHI's incoming block) that a path from
 * the loop's exit reaches without passing D again: U is reached before the
 * walk meets a block dominating the loop (an enclosing loop's header S, on
 * the loop's dominator chain), or U is dominated by such an S below D (the
 * value is read inside the enclosing loop and defined outside it).
 * *failed: an allocation failed. */
static bool fits_registers(anvil_ctx_t *ctx, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const ru_plan *plan,
                           bool *failed)
{
    unsigned registers = anvil_ctx_register_count(ctx, ANVIL_REGISTERS_GENERAL) + anvil_ctx_register_count(ctx, ANVIL_REGISTERS_VECTOR);
    ru_pressure pressure = { .ctx = ctx, .capacity = registers };
    pressure.listed = anvil_ctx_calloc(ctx, registers + 1, sizeof(*pressure.listed));
    bool *reached = anvil_ctx_calloc(ctx, cfg->count, sizeof(*reached));
    size_t *depth = anvil_ctx_calloc(ctx, cfg->count, sizeof(*depth)), *below = anvil_ctx_calloc(ctx, cfg->count, sizeof(*below));
    size_t *stack = anvil_ctx_calloc(ctx, cfg->count, sizeof(*stack));
    *failed = !pressure.listed || !reached || !depth || !below || !stack;
    bool fits = !*failed;
    /* The copies' counter, and RU_TEMPS values as wide as the body's widest. */
    unsigned temp = 1;
    for (size_t i = 0; i < plan->count; i++) {
        unsigned taken = plan->instrs[i]->result ? general_registers(ctx, plan->instrs[i]->result->type) : 1;
        temp = taken > temp ? taken : temp;
    }
    fits = fits && take_register(&pressure, NULL, general_registers(ctx, plan->phis[plan->counter]->result->type));
    for (unsigned own = 0; fits && own < RU_TEMPS; own++)
        fits = take_register(&pressure, NULL, temp);
    for (size_t p = 0; fits && p < plan->num_phis; p++)
        fits = take_register(&pressure, plan->phis[p]->result, 1);
    /* A stepped value's closed form lives across the copies' loop. */
    for (size_t p = 0; fits && (plan->closed || plan->streamed) && p < plan->num_phis; p++) {
        if (plan->stepped[p])
            fits = take_register(&pressure, NULL, general_registers(ctx, plan->phis[p]->result->type));
    }
    if (fits && defined_outside(cfg, loops, loop, plan->limit))
        fits = take_register(&pressure, plan->limit, 1);
    for (size_t i = 0; fits && i < plan->count; i++) {
        for (size_t o = 0; fits && o < plan->instrs[i]->num_operands; o++) {
            if (defined_outside(cfg, loops, loop, plan->instrs[i]->operands[o]))
                fits = take_register(&pressure, plan->instrs[i]->operands[o], 1);
        }
    }

    /* depth: 1 + the place on the loop's dominator chain from the entry,
     * 0 off it; below: the deepest such S dominating a block. */
    const anvil_instr_t *branch = plan->header->last;
    size_t exit = anvil_opt_cfg_index(cfg, branch->true_block == plan->body ? branch->false_block : branch->true_block);
    size_t length = 0;
    for (size_t block = loops->loops[loop].preheader; fits && block != SIZE_MAX; length++) {
        stack[length] = block;
        block = cfg->idom[block] == block ? SIZE_MAX : cfg->idom[block];
    }
    for (size_t index = 0; fits && index < length; index++)
        depth[stack[length - 1 - index]] = index + 1;
    size_t count = 0;
    if (fits && exit != SIZE_MAX) {
        stack[count++] = exit;
        reached[exit] = true;
    }
    while (count) {
        size_t block = stack[--count];
        for (size_t edge = cfg->successor_offsets[block]; !depth[block] && edge < cfg->successor_offsets[block + 1]; edge++) {
            size_t next = cfg->successors[edge];
            if (!reached[next] && !anvil_loop_contains(loops, loop, next)) {
                reached[next] = true;
                stack[count++] = next;
            }
        }
    }
    for (size_t rank = 0; fits && rank < cfg->reachable_count; rank++) {
        size_t block = cfg->rpo[rank], parent = cfg->idom[block];
        below[block] = parent != SIZE_MAX && parent != block ? below[parent] : 0;
        if (depth[block] && reached[block])
            below[block] = depth[block];
    }
    for (size_t rank = 0; fits && rank < cfg->reachable_count; rank++) {
        size_t block = cfg->rpo[rank];
        for (const anvil_instr_t *instr = cfg->blocks[block]->first; fits && instr; instr = instr->next) {
            for (size_t o = 0; fits && o < instr->num_operands; o++) {
                const anvil_value_t *value = instr->operands[o];
                size_t definer = value->kind == ANVIL_VAL_PARAM ? cfg->entry
                                 : value->kind == ANVIL_VAL_INSTR ? anvil_opt_cfg_index(cfg, value->data.instr->parent) : SIZE_MAX;
                size_t at = instr->op == ANVIL_OP_PHI ? anvil_opt_cfg_index(cfg, instr->phi_blocks[o]) : block;
                if (definer == SIZE_MAX || !depth[definer] || at == SIZE_MAX)
                    continue;
                if ((reached[at] && !depth[at]) || below[at] > depth[definer])
                    fits = take_register(&pressure, value, 1);
            }
        }
    }
    free(pressure.listed);
    free(reached);
    free(depth);
    free(below);
    free(stack);
    return fits && !*failed;
}

/* The instructions placed ahead of the loops, in order. */
typedef struct {
    anvil_instr_t *instrs[RU_SETUP_LIMIT];
    size_t count;
} ru_setup;

static anvil_value_t *ahead(ru_setup *setup, anvil_instr_t *instr)
{
    if (!instr || setup->count == RU_SETUP_LIMIT)
        return NULL;
    setup->instrs[setup->count++] = instr;
    return instr->result;
}

/* Whether a step of value p, an add of k*c, stays within its type: the
 * original step says so, or p is the counter of a loop comparing strictly
 * in its type's signedness to a limit it stops at (an inclusive limit may
 * be the type's last value, which the original loop passes by wrapping);
 * an unsigned value stepped down adds a carry. */
static bool step_fits(const ru_plan *plan, size_t p)
{
    const anvil_value_t *original = plan->nexts[p];
    const anvil_type_t *type = plan->phis[p]->result->type;
    if (plan->steps[p] < 0 && !type->is_signed)
        return false;
    if (original->kind == ANVIL_VAL_INSTR && original->data.instr->no_wrap)
        return true;
    return p == plan->counter && plan->stay != ANVIL_OP_CMP_NE && !anvil_op_holds_for_equal(plan->stay) && anvil_op_is_signed_compare(plan->stay) == type->is_signed;
}

/*   preheader: trips = n - i0 (i0 - n stepping down; + 1 for <= and >=;
 *              0 when the loop is not entered); rounds = trips >> log2(U);
 *              br trips u>= U, unroll.setup, unroll.rest
 *   unroll.setup: u0 = -rounds; br unroll.header
 *   unroll.header: u = phi [u0, unroll.setup], [u + 1, unroll.body];
 *                  v = phi [v0, unroll.setup], [..., unroll.body] (each value)
 *                  br u != 0, unroll.body, unroll.rest
 *   unroll.body: U copies of the body; copy k reads the previous copy's
 *                values, a stepped one as v + k*c, and takes an affine one
 *                from copy 0 (find_affine); then u + 1
 *   unroll.rest: r = phi [v0, preheader], [v, unroll.header] (each value);
 *                br header
 *   header: the remainder, entered with r.
 * On a target whose accesses advance their own base (plan->streamed), a
 * stepped value enters the remainder as v0 + rounds * U*c instead,
 * computed in unroll.setup: the copies' loop then leaves its stepped values
 * unread after it, and late loop strength reduction turns the addresses
 * they index into pointer increments.  Inside a loop that does not change
 * v0 or n (plan->closed), that value and the rounds are computed in the
 * preheader (rounds is 0 on the short path) and need no PHI: the whole
 * setup then leaves the enclosing loop (LICM), and so does what a pass
 * later derives from the remainder's start.  Everything is made before the
 * function changes. */
/* Copy `copy` of the body, for anvil_opt_clone_instr: a loop PHI reads
 * the copy's value of it, an instruction before `made` its copy. */
typedef struct {
    const ru_plan *plan;
    anvil_value_t *const *values, *const *results;
    size_t made;
} ru_copy_map;

static anvil_value_t *copy_operand(void *state, anvil_value_t *operand)
{
    const ru_copy_map *map = state;
    for (size_t p = 0; p < map->plan->num_phis; p++) {
        if (operand == map->plan->phis[p]->result)
            return map->values[p];
    }
    for (size_t c = 0; c < map->made; c++) {
        if (operand == map->plan->instrs[c]->result)
            return map->results[c];
    }
    return operand;
}

static bool unroll(anvil_func_t *func, ru_plan *plan, unsigned factor)
{
    anvil_ctx_t *ctx = func->owner_ctx;
    unsigned shift = 0;
    while ((1u << shift) < factor)
        shift++;
    anvil_block_t *setup_block = anvil_block_prepare(func, "unroll.setup"), *head = anvil_block_prepare(func, "unroll.header");
    anvil_block_t *work = anvil_block_prepare(func, "unroll.body"), *rest = anvil_block_prepare(func, "unroll.rest");
    if (!setup_block || !head || !work || !rest)
        return false;
    ru_setup before = { .count = 0 }, setup = { .count = 0 };
    anvil_type_t *type = plan->phis[plan->counter]->result->type;
    unsigned bits = anvil_type_bit_width(type);
    anvil_type_t *trip_type = anvil_type_int_of_width(ctx, bits, false), *counting = anvil_type_int_of_width(ctx, bits, true);
    anvil_value_t *start = plan->starts[plan->counter];
    anvil_value_t *none = anvil_opt_make_const_int(ctx, trip_type, 0), *single = anvil_opt_make_const_int(ctx, trip_type, 1);
    anvil_value_t *copies = anvil_opt_make_const_int(ctx, trip_type, factor), *amount = anvil_opt_make_const_int(ctx, trip_type, shift);
    anvil_value_t *zero = anvil_opt_make_const_int(ctx, counting, 0), *one = anvil_opt_make_const_int(ctx, counting, 1);
    if (!trip_type || !counting || !none || !single || !copies || !amount || !zero || !one)
        return false;

    /* The trip count (unsigned, of the counter's width) and its test, then
     * the copies' own counter. */
    bool up = plan->steps[plan->counter] > 0;
    anvil_value_t *trips = ahead(&before, anvil_opt_make_difference(ctx, type, up ? plan->limit : start, up ? start : plan->limit, "unroll.trips"));
    if (trips && !anvil_types_equal(type, trip_type)) {
        anvil_instr_t *cast = anvil_instr_create(ctx, ANVIL_OP_BITCAST, trip_type, "unroll.trips");
        trips = cast && anvil_instr_add_operand(cast, trips) ? ahead(&before, cast) : NULL;
    }
    if (trips && anvil_op_holds_for_equal(plan->stay))
        trips = ahead(&before, anvil_opt_make_binary(ctx, ANVIL_OP_ADD, trip_type, trips, single, "unroll.trips"));
    if (trips && plan->stay != ANVIL_OP_CMP_NE) {
        anvil_value_t *enter = ahead(&before, anvil_opt_make_binary(ctx, plan->stay, anvil_type_i1(ctx), start, plan->limit, "unroll.enter"));
        anvil_instr_t *select = enter ? anvil_instr_create(ctx, ANVIL_OP_SELECT, trip_type, "unroll.trips") : NULL;
        bool made = select && anvil_instr_add_operand(select, enter) && anvil_instr_add_operand(select, trips) && anvil_instr_add_operand(select, none);
        trips = made ? ahead(&before, select) : NULL;
    }
    anvil_value_t *enough = trips ? ahead(&before, anvil_opt_make_binary(ctx, ANVIL_OP_CMP_UGE, anvil_type_i1(ctx), trips, copies, "unroll.enough")) : NULL;
    ru_setup *rounding = plan->closed ? &before : &setup;
    anvil_value_t *rounds = enough ? ahead(rounding, anvil_opt_make_binary(ctx, ANVIL_OP_SHR, trip_type, trips, amount, "unroll.rounds")) : NULL;
    anvil_instr_t *signed_rounds = rounds ? anvil_instr_create(ctx, ANVIL_OP_BITCAST, counting, "unroll.rounds") : NULL;
    rounds = signed_rounds && anvil_instr_add_operand(signed_rounds, rounds) ? ahead(rounding, signed_rounds) : NULL;
    anvil_value_t *first = rounds ? ahead(&setup, anvil_opt_make_difference(ctx, counting, zero, rounds, "unroll.count")) : NULL;
    anvil_value_t *after[RU_PHI_LIMIT];
    for (size_t p = 0; p < plan->num_phis; p++) {
        after[p] = NULL;
        if (!plan->stepped[p] || !first || !(plan->closed || plan->streamed))
            continue;
        anvil_type_t *stepping = plan->phis[p]->result->type;
        anvil_value_t *n = rounds;
        if (!anvil_types_equal(stepping, counting)) {
            anvil_instr_t *cast = anvil_instr_create(ctx, anvil_opt_resize_op(bits, anvil_type_bit_width(stepping), true), stepping, "unroll.rounds");
            n = cast && anvil_instr_add_operand(cast, rounds) ? ahead(rounding, cast) : NULL;
        }
        anvil_value_t *stride = n ? anvil_opt_make_const_int(ctx, stepping, plan->steps[p] * (int64_t)factor) : NULL;
        anvil_value_t *distance = stride ? ahead(rounding, anvil_opt_make_binary(ctx, ANVIL_OP_MUL, stepping, n, stride, "unroll.distance")) : NULL;
        /* No no_wrap: the distance wraps where the value it reaches fits. */
        anvil_instr_t *moved = distance ? anvil_opt_make_binary(ctx, ANVIL_OP_ADD, stepping, plan->starts[p], distance, "unroll.after") : NULL;
        if (!(after[p] = ahead(rounding, moved)))
            return false;
    }
    anvil_instr_t *split = first ? anvil_instr_create(ctx, ANVIL_OP_BR_COND, ctx->type_void, NULL) : NULL;
    anvil_instr_t *enter_copies = split ? anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL) : NULL;
    anvil_instr_t *to_header = enter_copies ? anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL) : NULL;
    if (!to_header || !anvil_instr_add_operand(split, enough))
        return false;
    split->true_block = setup_block;
    split->false_block = rest;
    enter_copies->true_block = head;
    to_header->true_block = plan->header;

    anvil_instr_t *counter = anvil_opt_make_phi(ctx, counting, 2, "unroll.count");
    anvil_instr_t *phis[RU_PHI_LIMIT], *entries[RU_PHI_LIMIT];
    anvil_value_t *values[RU_PHI_LIMIT];
    if (!counter)
        return false;
    for (size_t p = 0; p < plan->num_phis; p++) {
        anvil_type_t *carried = plan->phis[p]->result->type;
        phis[p] = anvil_opt_make_phi(ctx, carried, 2, "unrolled");
        entries[p] = after[p] && plan->closed ? NULL : anvil_opt_make_phi(ctx, carried, 2, "unroll.rest");
        if (!phis[p] || (!entries[p] && !(after[p] && plan->closed)))
            return false;
        values[p] = phis[p]->result;
    }
    anvil_instr_t *more = anvil_opt_make_binary(ctx, ANVIL_OP_CMP_NE, anvil_type_i1(ctx), counter->result, zero, "unroll.more");
    anvil_instr_t *branch = more ? anvil_instr_create(ctx, ANVIL_OP_BR_COND, ctx->type_void, NULL) : NULL;
    if (!branch || !anvil_instr_add_operand(branch, more->result))
        return false;
    branch->true_block = work;
    branch->false_block = rest;

    anvil_value_t *firsts[RU_BODY_LIMIT];
    for (unsigned copy = 0; copy < factor; copy++) {
        anvil_value_t *results[RU_BODY_LIMIT];
        for (size_t i = 0; i < plan->count; i++) {
            const anvil_instr_t *original = plan->instrs[i];
            if (copy > 0 && plan->bases[i] != SIZE_MAX) {
                size_t p = plan->bases[i];
                /* An address offset is signed: a copy stepping down lies below copy 0. */
                int64_t distance = plan->scales[i] * plan->steps[p] * (int64_t)copy;
                anvil_value_t *offset = original->op == ANVIL_OP_GEP ? anvil_opt_make_gep_offset(ctx, original->operands[1]->type, distance)
                                                                     : anvil_opt_make_const_int(ctx, original->result->type, distance);
                anvil_instr_t *moved = offset ? anvil_opt_make_binary(ctx, original->op == ANVIL_OP_GEP ? ANVIL_OP_GEP : ANVIL_OP_ADD, original->result->type,
                                                                      firsts[i], offset, original->op == ANVIL_OP_GEP ? "unroll.at" : original->result->name)
                                              : NULL;
                if (!moved)
                    return false;
                moved->aux_type = original->aux_type;
                anvil_block_append_prepared(work, moved);
                results[i] = moved->result;
                continue;
            }
            ru_copy_map map = {plan, values, results, i};
            anvil_instr_t *clone = anvil_opt_clone_instr(ctx, original, copy_operand, NULL, &map);
            if (!clone)
                return false;
            results[i] = clone->result;
            anvil_block_append_prepared(work, clone);
        }
        if (copy == 0) {
            for (size_t i = 0; i < plan->count; i++)
                firsts[i] = results[i];
        }
        /* The values the next copy reads: a stepped one from the PHI. */
        anvil_value_t *next[RU_PHI_LIMIT];
        for (size_t p = 0; p < plan->num_phis; p++) {
            if (!plan->stepped[p]) {
                const anvil_value_t *latch = plan->nexts[p];
                next[p] = (anvil_value_t *)latch;
                for (size_t q = 0; q < plan->num_phis; q++) {
                    if (latch == plan->phis[q]->result)
                        next[p] = values[q];
                }
                for (size_t c = 0; c < plan->count; c++) {
                    if (latch == plan->instrs[c]->result)
                        next[p] = results[c];
                }
                continue;
            }
            anvil_type_t *stepping = plan->phis[p]->result->type;
            anvil_value_t *step = anvil_opt_make_const_int(ctx, stepping, plan->steps[p] * (int64_t)(copy + 1));
            anvil_instr_t *stepped = step ? anvil_opt_make_binary(ctx, ANVIL_OP_ADD, stepping, phis[p]->result, step, "unroll.step") : NULL;
            if (!stepped)
                return false;
            stepped->no_wrap = step_fits(plan, p);
            anvil_block_append_prepared(work, stepped);
            next[p] = stepped->result;
        }
        for (size_t p = 0; p < plan->num_phis; p++)
            values[p] = next[p];
    }
    anvil_instr_t *advance = anvil_opt_make_binary(ctx, ANVIL_OP_ADD, counting, counter->result, one, "unroll.count.next");
    anvil_instr_t *back = advance ? anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL) : NULL;
    if (!back)
        return false;
    advance->no_wrap = true;
    back->true_block = head;
    anvil_block_append_prepared(work, advance);
    anvil_block_append_prepared(work, back);

    /* Commit: the trip test ends the preheader, the copies' loop and the
     * remainder's entry follow it. */
    anvil_instr_t *jump = plan->preheader->last;
    for (size_t index = 0; index < before.count; index++)
        anvil_opt_insert_before(jump, before.instrs[index]);
    anvil_opt_erase_instr(jump);
    anvil_block_append_prepared(plan->preheader, split);
    for (size_t index = 0; index < setup.count; index++)
        anvil_block_append_prepared(setup_block, setup.instrs[index]);
    anvil_block_append_prepared(setup_block, enter_copies);
    anvil_func_insert_block_after(func, plan->preheader, setup_block);
    anvil_func_insert_block_after(func, setup_block, head);
    anvil_func_insert_block_after(func, head, work);
    anvil_func_insert_block_after(func, work, rest);
    anvil_opt_phi_append(counter, first, setup_block);
    anvil_opt_phi_append(counter, advance->result, work);
    anvil_block_append_prepared(head, counter);
    for (size_t p = 0; p < plan->num_phis; p++) {
        anvil_opt_phi_append(phis[p], plan->starts[p], setup_block);
        anvil_opt_phi_append(phis[p], values[p], work);
        anvil_block_append_prepared(head, phis[p]);
        if (entries[p]) {
            anvil_opt_phi_append(entries[p], plan->starts[p], plan->preheader);
            anvil_opt_phi_append(entries[p], after[p] ? after[p] : phis[p]->result, head);
            anvil_block_append_prepared(rest, entries[p]);
        }
        anvil_instr_t *phi = plan->phis[p];
        for (size_t item = 0; item < phi->num_phi_incoming; item++) {
            if (phi->phi_blocks[item] == plan->preheader) {
                phi->operands[item] = entries[p] ? entries[p]->result : after[p];
                phi->phi_blocks[item] = rest;
            }
        }
    }
    anvil_block_append_prepared(head, more);
    anvil_block_append_prepared(head, branch);
    anvil_block_append_prepared(rest, to_header);
    plan->header->unrolled = true;
    head->unrolled = true;
    return true;
}

/* Unrolls loop `loop` when it takes it (anvil_opt_rewrite_loops). */
static bool unroll_loop(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_def_use_t *uses, size_t loop,
                        void *state, bool *failed)
{
    (void)uses;
    const anvil_unroll_policy_t *policy = state;
    ru_plan plan;
    if (!recognize(cfg, loops, loop, &plan))
        return false;
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(func->owner_ctx);
    find_affine(&plan, arch ? arch->ptr_size * 8 : 0);
    size_t parent = loops->loops[loop].parent;
    plan.streamed = arch && arch->address_increments;
    plan.closed = parent != SIZE_MAX && hoistable(cfg, loops, parent, plan.starts[plan.counter], RU_HOIST_DEPTH) &&
                  hoistable(cfg, loops, parent, plan.limit, RU_HOIST_DEPTH);
    /* A power of two: the rounds are a shift.  A known trip count runs
     * the copies twice at least. */
    unsigned factor = anvil_opt_unroll_factor(policy, body_cost(&plan));
    uint64_t trips;
    if (constant_trips(&plan, &trips)) {
        while (factor > 1 && trips < 2 * (uint64_t)factor)
            factor /= 2;
    }
    if (factor < 2 || !fits_registers(func->owner_ctx, cfg, loops, loop, &plan, failed))
        return false;
    *failed = !unroll(func, &plan, factor);
    return !*failed;
}

/* Every loop that takes it in one run: an unrolled loop's header and the
 * copies' loop are marked, so each loop is taken once. */
anvil_pass_result_t anvil_pass_runtime_unroll(anvil_func_t *func)
{
    if (!func || !func->owner_ctx || !func->entry)
        return ANVIL_PASS_RUN_ERROR;
    anvil_unroll_policy_t policy = anvil_opt_unroll_policy(func->owner_ctx);
    if (policy.factor_limit < 2)
        return ANVIL_PASS_RUN_UNCHANGED;
    return anvil_opt_rewrite_loops(func, false, unroll_loop, &policy);
}
