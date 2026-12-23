/*
 * Loop vectorization.
 *
 * An innermost counted loop
 *
 *     header:  i = phi [start, preheader], [i + 1, body]
 *              br (i < n | i u< n | i != n), body, exit
 *     body:    straight-line lane-wise arithmetic over base[i] accesses
 *              br header
 *
 * gets a vector copy that runs while a whole vector of iterations remains;
 * the original loop, entered with the vector loop's final index, finishes
 * the rest, unless a cheaper remainder does (vector_total): masked vector
 * iterations where the target has masked accesses (build_tail), or a
 * narrower vector loop the next round builds in front of the scalar one.
 * Bases whose distance is unknown are checked at run time: when two
 * accessed bases (one of them stored through) are closer than one vector
 * the vector loop and its masked iterations are skipped, as they are for a
 * trip too short for one vector iteration.
 *
 * An open search (match_open_loop) has no trip test: its header reads one
 * stream and leaves on a lane condition.  Its vector loop has no end; it
 * reads aligned vectors from the one holding base[start] (lanes before
 * the start masked off) until one holds a leaving lane, and the scalar
 * loop resumes at that vector to find the exact one.  The vector width is
 * the cheapest of those up to the target's preferred one
 * (anvil_vector_preferred_bytes); lane counts and legality come from the
 * backend's vector_operation_cost, so nothing here knows a target.
 */
#include "anvil/anvil_analysis.h"
#include "anvil/anvil_opt.h"
#include "opt_utils.h"
#include "loop_utils.h"

#include <stdlib.h>
#include <stdio.h>
#include <string.h>

enum {
    LV_BODY_LIMIT = 64,
    LV_CHAIN_LIMIT = 4,         /* blocks of the body (the last is the latch) */
    LV_REDUCTION_LIMIT = 4,     /* accumulators besides the index */
    LV_STREAM_LIMIT = 6,
    LV_GEP_OPERANDS = 8,
    /* Cost model, in the cost hook's units (a scalar operation costs 1). */
    LV_ASSUMED_TRIPS = 64,      /* trip count when it is not a constant */
    LV_RESUMED_TRIPS = 4,       /* the same for an open search resuming a position its enclosing loop carries */
    LV_FOLLOW_STEPS = 16,       /* values visited from a resumed start back to the index */
    LV_LOOP_OVERHEAD = 2,       /* increment, compare and branch per iteration */
    LV_SETUP_COST = 4,          /* vector end computation */
    LV_CHECK_COST = 6,          /* one run-time overlap check */
    LV_EXIT_COST = 1,           /* the branch of one early exit */
    LV_TAIL_ENTRY = 3,          /* the masked tail's remaining count, test and branch */
    LV_TAIL_SKIP = 1,           /* the tail's test and branch with nothing remaining */
    LV_TAIL_COUNT = 2,          /* a masked iteration's lane count, min(remaining, lanes) */
    /* A masked iteration's update of the remaining count, and its back
     * edge: the count's copy and the jump (the latch also leaves to the
     * join). */
    LV_TAIL_STEP = 1,
    LV_TAIL_LATCH = 2,
    /* The masked accesses' index extended and scaled to bytes once, and
     * each access's base added: they take their address in a register
     * (R251). */
    LV_TAIL_INDEX = 2,
    LV_TAIL_ADDRESS = 1,
    LV_MASK_BUILD = 1,          /* the count's conversion to the mask lanes */
    LV_WIDTH_LIMIT = 8,         /* narrower widths kept as epilogue candidates */
    /* An epilogue's entry, run on every call whether iterations remain or
     * not: its vector end and trip test, the vector loop's verdict joined
     * in, and the scalar loop's test after it. */
    LV_EPILOGUE_ENTRY = 12,
    /* Interleaving: copies of the vector body per vector iteration, each
     * with its own accumulators, for loops whose accumulators chain one
     * vector operation's latency into the next; bodies up to this many
     * instructions, accumulators and a few temporaries per copy within
     * the target's floating-point/vector registers. */
    LV_INTERLEAVE = 2,
    LV_PARTS = 8,               /* vectors of one value of mixed widths: 64-bit lanes beside bytes */
    LV_STEPS = 4,               /* lane conversion steps (lv_step) of one cast */
    LV_INTERLEAVE_BODY = 24,
    LV_INTERLEAVE_TEMPS = 3,
    LV_INTERLEAVE_GPRS = 16,
};

/* LV_WIDE: an integer wider than the lanes whose low lane-width bits are
 * all that a later truncation to the lanes keeps (narrow operands promoted
 * to a wider type); it is computed in the lane type. */
/* LV_MASK: a comparison of lane values, which becomes a lane mask and may
 * only choose between lanes in a select. */
/* LV_BOUND: part of a clamp of a widened sum or difference of lanes to the
 * lanes' range (a comparison with a bound, or a select applying one bound
 * of two): the select completing the clamp computes the saturating lane
 * operation (LV_WIDE, `saturating`), these are not built. */
/* LV_ACCUM: an accumulator wider than the lanes adding one lane widened by
 * one extension (a sum of narrow elements), or the product of two such
 * (LV_DOT, a dot product of narrow elements): it accumulates the narrow
 * lanes or their products into a vector of wider ones (ACCUM_ZEXT/SEXT,
 * DOT_*). */
/* LV_DOT: the product of two extended lanes an LV_ACCUM update adds (first
 * classified LV_WIDE, a widened operation), or a bitcast of it changing
 * only its signedness; it is not built. */

/* An accumulator: a header PHI besides the index, starting at `init`,
 * updated once per iteration by `update` (an associative operation of it
 * and lane values) and read after the loop only through the PHI.  The
 * vector loop accumulates lane by lane from the operation's identity (min
 * and max: from init) and combines the lanes with `reduce` at the end. */
typedef struct {
    anvil_instr_t *phi, *update;
    anvil_value_t *init;
    anvil_op_t reduce;
    anvil_op_t combine;      /* the operation, seen through a truncation of
                                C-promoted narrow lanes (SELECT: min/max) */
    /* LV_ACCUM updates: ACCUM_ZEXT/SEXT or DOT_*, the update operand
     * holding the extension or the product, the accumulator vector the
     * target takes and its cost.  A product's factors in DOT order
     * (`swapped`: the multiply's second operand first) and, where a
     * product at four times the lanes' width costs less halved, the
     * operation summing the factors widened to twice their width
     * (`halved`; NOP: one DOT). */
    anvil_op_t accumulate;
    size_t lane_side;
    anvil_type_t *vector;
    unsigned cost;
    bool swapped;
    anvil_op_t halved;
} lv_reduction;
/* LV_CONVERT (mixed widths only): a cast of lane values, built as the
 * lane conversion steps the target prices (lv_step). */
typedef enum { LV_SKIP, LV_INDEX, LV_ADDRESS, LV_VECTOR, LV_STORE, LV_WIDE, LV_MASK, LV_ACCUM, LV_DOT, LV_BOUND, LV_CONVERT } lv_class_t;

/* One step of a lane conversion: lanes of one width converted in place
 * (LANES), each half of a vector's lanes into lanes twice as wide (WIDEN),
 * or two vectors' lanes into one of lanes half as wide (NARROW); `to` is
 * the resulting lane type. */
typedef enum { LV_STEP_LANES, LV_STEP_WIDEN, LV_STEP_NARROW } lv_step_kind;
typedef struct {
    lv_step_kind kind;
    anvil_op_t cast;
    anvil_type_t *to;
} lv_step;

/* The bounds a clamp applies (lv_plan.clamp). */
enum { LV_CLAMP_HIGH = 1, LV_CLAMP_LOW = 2 };

/* Who runs the iterations a vector loop leaves (fewer than one step). */
typedef enum { LV_REMAINDER_SCALAR, LV_REMAINDER_MASKED, LV_REMAINDER_NARROWER } lv_remainder_t;

/* A width the loop was priced at: a vector loop of `lanes`, its cost per
 * vector iteration and its setup. */
typedef struct {
    size_t bytes, lanes;
    unsigned vector_cost;
    uint64_t setup;
} lv_width;

typedef struct {
    anvil_func_t *func;
    anvil_ctx_t *ctx;
    anvil_block_t *preheader, *header;
    /* The body: blocks each leaving the loop on a data-dependent condition
     * (an early exit) or going on to the next, the last (the latch) going
     * back to the header.  A loop without early exits has one. */
    anvil_block_t *chain[LV_CHAIN_LIMIT];
    size_t chain_count;
    bool exit_on_true[LV_CHAIN_LIMIT];    /* which edge of chain[j]'s branch leaves */
    anvil_instr_t *phi, *increment, *compare;
    anvil_value_t *start, *limit;
    bool bounded;                     /* < or u<: the vector end needs start < n */
    /* An open search: no limit; the header (chain[0]) leaves on a lane
     * condition.  While building: the lanes the vector loop may leave on
     * (the first vector's from the start on, then all). */
    bool open;
    anvil_value_t *keep;
    anvil_type_t *element, *vector;
    size_t lanes;
    anvil_instr_t *instrs[LV_BODY_LIMIT];
    lv_class_t classes[LV_BODY_LIMIT];
    size_t count;
    size_t block_of[LV_BODY_LIMIT];       /* chain index of instrs[i] */
    /* LV_MASK: the comparison on the lanes, narrowed when the scalar one
     * compares widened lanes (see narrow_compare). */
    anvil_op_t lane_op[LV_BODY_LIMIT];
    bool narrowed[LV_BODY_LIMIT];
    /* Shifts by a loop-invariant count: true when the target takes the
     * scalar count for every lane (UNIFORM), false when it is splat. */
    bool uniform[LV_BODY_LIMIT];
    /* Clamps (LV_BOUND selects and the saturating LV_WIDE select ending
     * them): the bounds applied so far and the clamped sum's position;
     * lane_op holds the saturating operation. */
    uint8_t clamp[LV_BODY_LIMIT];
    size_t clamp_source[LV_BODY_LIMIT];
    bool saturating[LV_BODY_LIMIT];
    /* Estimated costs: one scalar iteration, one vector iteration, and the
     * preheader's broadcasts. */
    unsigned scalar_cost, vector_cost, splat_cost;
    lv_reduction reductions[LV_REDUCTION_LIMIT];
    size_t num_reductions;
    /* Distinct address streams (one GEP each) and whether one is stored. */
    anvil_instr_t *streams[LV_STREAM_LIMIT];
    bool stored[LV_STREAM_LIMIT];
    size_t num_streams;
    size_t interleave;                /* vector body copies per iteration */
    /* Mixed widths (classify_mixed): `element` is the narrowest lane type
     * and `lanes` its count; a value of a lane type k times as wide is k
     * vectors (parts) of lanes / k lanes, part p holding lanes p * lanes / k
     * onwards.  lane_type: each body value's element (an address's pointee,
     * a comparison's operands', a store's value); steps: each cast's
     * conversion. */
    bool mixed;
    anvil_type_t *lane_type[LV_BODY_LIMIT];
    anvil_type_t *widest;
    lv_step steps[LV_BODY_LIMIT][LV_STEPS];
    uint8_t num_steps[LV_BODY_LIMIT];
    /* The masked tail at this width (price_tail): a masked iteration's
     * cost (0: none), whether its accesses take the lane count (else a lane
     * mask), and whether it builds a lane mask (for that form, and for
     * accumulators keeping their lanes past the count). */
    unsigned tail_cost;
    bool tail_count, tail_mask;
    /* The narrower widths priced (choose_width): epilogue candidates. */
    lv_width widths[LV_WIDTH_LIMIT];
    size_t num_widths;
    /* The remainder chosen, and an epilogue's width. */
    lv_remainder_t remainder;
    size_t remainder_bytes;
    /* While building the body: invariants already broadcast (shared by
     * the body copies); in a masked iteration its accesses' control, the
     * lane mask and zero lanes (what an accumulated lane past the count
     * becomes). */
    struct lv_map_s *invariants;
    /* While building the body and the reductions' tails: the scalar
     * instruction (a reduction's PHI for its tail) whose source location
     * what make() creates takes. */
    const anvil_instr_t *origin;
    anvil_value_t *control, *lane_mask, *zero;
    /* A lane table lane_numbers needs and the module lacks, added at the
     * commit (add_lane_table): its type, initializer and name, and the
     * address that reads it. */
    struct {
        anvil_type_t *type;
        anvil_value_t *init;
        anvil_instr_t *address;
        char name[64];
    } lane_table;
} lv_plan;

static anvil_block_t *latch(const lv_plan *plan)
{
    return plan->chain[plan->chain_count - 1];
}

static bool in_scalar_loop(const lv_plan *plan, const anvil_block_t *block)
{
    if (block == plan->header)
        return true;
    for (size_t at = 0; at < plan->chain_count; at++)
        if (plan->chain[at] == block)
            return true;
    return false;
}

static bool in_loop(const lv_plan *plan, const anvil_value_t *value)
{
    return value->kind == ANVIL_VAL_INSTR && value->data.instr && in_scalar_loop(plan, value->data.instr->parent);
}


static size_t body_index(const lv_plan *plan, const anvil_value_t *value)
{
    for (size_t index = 0; index < plan->count; index++) {
        if (plan->instrs[index]->result == value)
            return index;
    }
    return SIZE_MAX;
}

static lv_class_t operand_class(const lv_plan *plan, const anvil_value_t *value)
{
    if (value == plan->phi->result)
        return LV_INDEX;
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        if (value == plan->reductions[reduction].phi->result)
            return LV_VECTOR;
    }
    size_t index = body_index(plan, value);
    return index == SIZE_MAX ? LV_SKIP : plan->classes[index];
}

/* A vector lane value: computed in the body, or loop-invariant (splat). */
static bool lane_operand(const lv_plan *plan, const anvil_value_t *value)
{
    if (!in_loop(plan, value))
        return anvil_types_equal(value->type, plan->element) && value->kind != ANVIL_VAL_GLOBAL;
    return operand_class(plan, value) == LV_VECTOR;
}

/* Two addresses of one stream: the same walk up to the index. */
static bool same_stream(const anvil_instr_t *left, const anvil_instr_t *right)
{
    if (left->num_operands != right->num_operands || !anvil_types_equal(left->aux_type, right->aux_type))
        return false;
    for (size_t operand = 0; operand + 1 < left->num_operands; operand++) {
        if (left->operands[operand] != right->operands[operand])
            return false;
    }
    return true;
}

static bool note_stream(lv_plan *plan, anvil_instr_t *gep, bool stored)
{
    for (size_t index = 0; index < plan->num_streams; index++) {
        if (same_stream(plan->streams[index], gep)) {
            plan->stored[index] |= stored;
            return true;
        }
    }
    if (plan->num_streams == LV_STREAM_LIMIT)
        return false;
    plan->streams[plan->num_streams] = gep;
    plan->stored[plan->num_streams++] = stored;
    return true;
}

/* The address of one lane element of type `type`, accessed: a walk whose
 * last index is the loop index and lands on the element, so consecutive
 * iterations are adjacent. */
static anvil_instr_t *lane_address(const lv_plan *plan, const anvil_value_t *pointer, const anvil_type_t *type)
{
    if (operand_class(plan, pointer) != LV_ADDRESS)
        return NULL;
    anvil_instr_t *gep = pointer->data.instr;
    return anvil_types_equal(gep->result->type->data.pointee, type) ? gep : NULL;
}

/* Two-operand operations that act on each lane alone. */
static bool lane_arithmetic(anvil_op_t op)
{
    switch (op) {
    case ANVIL_OP_FADD:
    case ANVIL_OP_FSUB:
    case ANVIL_OP_FMUL:
    case ANVIL_OP_FDIV:
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
    case ANVIL_OP_MUL:
    case ANVIL_OP_AND:
    case ANVIL_OP_OR:
    case ANVIL_OP_XOR:
    case ANVIL_OP_SMIN:
    case ANVIL_OP_SMAX:
    case ANVIL_OP_UMIN:
    case ANVIL_OP_UMAX:
        return true;
    default:
        return false;
    }
}

/* Wrapping integer operations whose low N result bits depend only on the
 * low N bits of their operands. */
static bool keeps_low_bits(anvil_op_t op)
{
    return op == ANVIL_OP_ADD || op == ANVIL_OP_SUB || op == ANVIL_OP_MUL || op == ANVIL_OP_AND || op == ANVIL_OP_OR ||
           op == ANVIL_OP_XOR;
}

/* A widened operation computable in the lanes: every operand is widened
 * lane data or loop-invariant, and some operand is widened lane data. */
static bool narrowable(const lv_plan *plan, const anvil_instr_t *instr)
{
    if (!keeps_low_bits(instr->op) || instr->num_operands != 2 || !plan->element || !anvil_type_is_integer(plan->element) ||
        instr->result->type->size <= plan->element->size)
        return false;
    bool widened = false;
    for (size_t operand = 0; operand < 2; operand++) {
        const anvil_value_t *value = instr->operands[operand];
        if (operand_class(plan, value) == LV_WIDE)
            widened = true;
        else if (in_loop(plan, value) || value->kind == ANVIL_VAL_GLOBAL)
            return false;
    }
    return widened;
}

/* A widened lane value, or an invariant: an operand of a widened
 * operation. */
static bool wide_lanes(const lv_plan *plan, const anvil_value_t *value)
{
    return operand_class(plan, value) == LV_WIDE || (!in_loop(plan, value) && value->kind != ANVIL_VAL_GLOBAL);
}

/* Whether instrs[index] is a widening extension of lane data: ext(lane),
 * classified LV_WIDE. */
static bool lane_extension(const lv_plan *plan, size_t index)
{
    anvil_op_t op = plan->instrs[index]->op;
    return plan->classes[index] == LV_WIDE && (op == ANVIL_OP_ZEXT || op == ANVIL_OP_SEXT);
}

/* Whether `value` is ext(lane) widened from the lanes (lane_extension). */
static bool extended_lane(const lv_plan *plan, const anvil_value_t *value)
{
    size_t at = body_index(plan, value);
    return at != SIZE_MAX && lane_extension(plan, at);
}

/* The lane value a widening extension of lane data extends, or `value`. */
static const anvil_value_t *strip_extension(const lv_plan *plan, const anvil_value_t *value)
{
    return extended_lane(plan, value) ? value->data.instr->operands[0] : value;
}

/* Whether a constant survives widening from the lanes by `extend`. */
static bool fits_lanes(const lv_plan *plan, anvil_op_t extend, int64_t value)
{
    unsigned bits = (unsigned)plan->element->size * 8;
    if (bits >= 64)
        return true;
    int64_t min, max;
    anvil_opt_int_limits(bits, extend == ANVIL_OP_ZEXT, &min, &max);
    return value >= min && value <= max;
}

/* The reduction of a minimum or maximum operation; NOP for another. */
static anvil_op_t min_max_reduce(anvil_op_t extreme)
{
    switch (extreme) {
    case ANVIL_OP_SMIN:
        return ANVIL_OP_REDUCE_SMIN;
    case ANVIL_OP_SMAX:
        return ANVIL_OP_REDUCE_SMAX;
    case ANVIL_OP_UMIN:
        return ANVIL_OP_REDUCE_UMIN;
    case ANVIL_OP_UMAX:
        return ANVIL_OP_REDUCE_UMAX;
    default:
        return ANVIL_OP_NOP;
    }
}

/* The extension (ZEXT or SEXT) widening both operands of `instr` from the
 * lanes the same way, each lane data or an invariant that fits the lanes
 * (narrow values promoted for the operation); NOP when there is none. */
static anvil_op_t narrow_extension(const lv_plan *plan, const anvil_instr_t *instr)
{
    if (instr->num_operands != 2 || !plan->element || !anvil_type_is_integer(plan->element))
        return ANVIL_OP_NOP;
    anvil_op_t extend = ANVIL_OP_NOP;
    for (size_t operand = 0; operand < 2; operand++) {
        const anvil_value_t *value = instr->operands[operand];
        if (in_loop(plan, value)) {
            const anvil_instr_t *wide = value->data.instr;
            if (operand_class(plan, value) != LV_WIDE || (wide->op != ANVIL_OP_ZEXT && wide->op != ANVIL_OP_SEXT) ||
                (extend != ANVIL_OP_NOP && extend != wide->op))
                return ANVIL_OP_NOP;
            extend = wide->op;
        }
    }
    if (extend == ANVIL_OP_NOP)
        return ANVIL_OP_NOP;
    for (size_t operand = 0; operand < 2; operand++) {
        const anvil_value_t *value = instr->operands[operand];
        if (in_loop(plan, value))
            continue;
        bool same_extension = value->kind == ANVIL_VAL_INSTR && value->data.instr->op == extend &&
                              anvil_types_equal(value->data.instr->operands[0]->type, plan->element);
        if (!same_extension && !(value->kind == ANVIL_VAL_CONST_INT && fits_lanes(plan, extend, value->data.i)))
            return ANVIL_OP_NOP;
    }
    return extend;
}

/* A minimum or maximum of lanes widened the same way: the same operation
 * on the lanes, signed becoming unsigned for zero-extended lanes (both
 * extensions keep each order).  *op is the lane operation. */
static bool narrow_min_max(const lv_plan *plan, const anvil_instr_t *instr, anvil_op_t *op)
{
    if (min_max_reduce(instr->op) == ANVIL_OP_NOP)
        return false;
    anvil_op_t extend = narrow_extension(plan, instr);
    if (extend == ANVIL_OP_NOP)
        return false;
    *op = extend != ANVIL_OP_ZEXT ? instr->op : instr->op == ANVIL_OP_SMIN ? ANVIL_OP_UMIN : instr->op == ANVIL_OP_SMAX ? ANVIL_OP_UMAX : instr->op;
    return true;
}

/* A comparison of lanes widened the same way (narrow_extension): the
 * same comparison on the lanes, signed order becoming unsigned for
 * zero-extended lanes.  *op is the lane comparison. */
static bool narrow_compare(const lv_plan *plan, const anvil_instr_t *instr, anvil_op_t *op)
{
    anvil_op_t extend = instr->op == ANVIL_OP_FCMP ? ANVIL_OP_NOP : narrow_extension(plan, instr);
    if (extend == ANVIL_OP_NOP)
        return false;
    *op = extend == ANVIL_OP_ZEXT ? anvil_op_unsigned_order(instr->op) : instr->op;
    /* The lane type's signedness must match the order compared. */
    return !anvil_op_is_order_compare(instr->op) || anvil_op_is_unsigned_compare(*op) == !plan->element->is_signed;
}

/* ext(x) * ext(y) of two lanes extended to one type (see LV_DOT). */
static bool dot_product(const lv_plan *plan, const anvil_instr_t *instr)
{
    return instr->op == ANVIL_OP_MUL && instr->num_operands == 2 && extended_lane(plan, instr->operands[0]) &&
           extended_lane(plan, instr->operands[1]) && anvil_types_equal(instr->operands[0]->type, instr->result->type) &&
           anvil_types_equal(instr->operands[1]->type, instr->result->type);
}

/* A bitcast between integers of one width: it changes only the
 * signedness. */
static bool sign_change(const anvil_instr_t *instr)
{
    return instr->op == ANVIL_OP_BITCAST && instr->num_operands == 1 && anvil_type_is_integer(instr->result->type) &&
           anvil_type_is_integer(instr->operands[0]->type) && instr->result->type->size == instr->operands[0]->type->size;
}

/* The product ext(x) * ext(y) `value` is, directly or through a bitcast
 * changing only its signedness (a sum of signed products into an unsigned
 * accumulator); NULL when it is none. */
static const anvil_instr_t *added_product(const lv_plan *plan, const anvil_value_t *value)
{
    lv_class_t class = operand_class(plan, value);
    if (class != LV_WIDE && class != LV_DOT)
        return NULL;
    const anvil_instr_t *instr = value->data.instr;
    if (sign_change(instr))
        return added_product(plan, instr->operands[0]);
    return dot_product(plan, instr) ? instr : NULL;
}

/* acc + ext(lane) or acc + ext(x) * ext(y), with acc a header PHI wider
 * than the lanes (see LV_ACCUM); match_reductions checks that acc is an
 * accumulator. */
static bool accumulates_extension(const lv_plan *plan, const anvil_instr_t *instr)
{
    if (instr->op != ANVIL_OP_ADD || instr->num_operands != 2 || !plan->element || !anvil_type_is_integer(plan->element) ||
        instr->result->type->size <= plan->element->size)
        return false;
    for (size_t side = 0; side < 2; side++) {
        const anvil_value_t *acc = instr->operands[1 - side], *ext = instr->operands[side];
        bool phi = false;
        for (size_t reduction = 0; reduction < plan->num_reductions; reduction++)
            phi |= plan->reductions[reduction].phi->result == acc;
        if (phi && (extended_lane(plan, ext) || added_product(plan, ext)) && anvil_types_equal(ext->type, instr->result->type))
            return true;
    }
    return false;
}

/* A widened sum or difference of two lanes extended as the lanes' type
 * says (zero for unsigned lanes, sign for signed): the value a clamp may
 * saturate. */
static bool saturable(const lv_plan *plan, const anvil_value_t *value)
{
    if (operand_class(plan, value) != LV_WIDE || (value->data.instr->op != ANVIL_OP_ADD && value->data.instr->op != ANVIL_OP_SUB) ||
        !plan->element || !anvil_type_is_integer(plan->element))
        return false;
    anvil_op_t extend = plan->element->is_signed ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT;
    for (size_t operand = 0; operand < 2; operand++) {
        const anvil_value_t *lane = value->data.instr->operands[operand];
        if (operand_class(plan, lane) != LV_WIDE || lane->data.instr->op != extend)
            return false;
    }
    return true;
}

/* A clamp's value so far: the saturable sum, or a select applying one of
 * its bounds. */
static bool clamped_value(const lv_plan *plan, const anvil_value_t *value)
{
    size_t at = body_index(plan, value);
    return saturable(plan, value) || (at != SIZE_MAX && plan->classes[at] == LV_BOUND && plan->instrs[at]->op == ANVIL_OP_SELECT);
}

/* A comparison of a clamp's value with a constant (LV_BOUND; the select
 * using it is checked in match_clamp). */
static bool clamp_test(const lv_plan *plan, const anvil_instr_t *compare)
{
    if (compare->op == ANVIL_OP_FCMP || compare->num_operands != 2)
        return false;
    for (size_t side = 0; side < 2; side++) {
        if (clamped_value(plan, compare->operands[side]) && compare->operands[1 - side]->kind == ANVIL_VAL_CONST_INT)
            return true;
    }
    return false;
}

/* select(compare, x, y) as one bound of a clamp: compare normalized to
 * `v > k` choosing on_true/on_false; a high bound is (v > k ? H : v) with
 * k in {H - 1, H}, a low one (v > k ? v : L) with k in {L - 1, L}, H and L
 * the lanes' range.  Records the bounds so far; the select completing the
 * ones the sum's range needs is the saturating operation. */
static bool match_clamp(lv_plan *plan, size_t index, const anvil_instr_t *select)
{
    const anvil_instr_t *compare = select->operands[0]->data.instr;
    size_t side = clamped_value(plan, compare->operands[0]) ? 0 : 1;
    const anvil_value_t *value = compare->operands[side];
    int64_t k = compare->operands[1 - side]->data.i;
    const anvil_value_t *on_true = select->operands[1], *on_false = select->operands[2];
    /* `v op k` (or `k op v`, mirrored) as v > k', swapping the arms of a
     * negation. */
    anvil_op_t op = compare->op;
    if (side == 1)
        op = anvil_op_swapped_compare(op);
    switch (op) {
    case ANVIL_OP_CMP_GT: case ANVIL_OP_CMP_UGT: break;
    case ANVIL_OP_CMP_GE: case ANVIL_OP_CMP_UGE: k--; break;
    case ANVIL_OP_CMP_LE: case ANVIL_OP_CMP_ULE: { const anvil_value_t *t = on_true; on_true = on_false; on_false = t; break; }
    case ANVIL_OP_CMP_LT: case ANVIL_OP_CMP_ULT: { const anvil_value_t *t = on_true; on_true = on_false; on_false = t; k--; break; }
    default: return false;
    }
    /* Unsigned comparisons agree with signed ones only on non-negative
     * values: an unsigned clamp of a signed range is no saturation. */
    if (anvil_op_is_unsigned_compare(op) && plan->element->is_signed)
        return false;

    unsigned bits = (unsigned)plan->element->size * 8;
    int64_t low, high;
    anvil_opt_int_limits(bits, !plan->element->is_signed, &low, &high);
    uint8_t bound;
    if (on_false == value && on_true->kind == ANVIL_VAL_CONST_INT && on_true->data.i == high && (k == high - 1 || k == high))
        bound = LV_CLAMP_HIGH;
    else if (on_true == value && on_false->kind == ANVIL_VAL_CONST_INT && on_false->data.i == low && (k == low - 1 || k == low))
        bound = LV_CLAMP_LOW;
    else
        return false;

    size_t at = body_index(plan, value);
    bool from_sum = saturable(plan, value);
    size_t source = from_sum ? at : plan->clamp_source[at];
    uint8_t bounds = (uint8_t)((from_sum ? 0 : plan->clamp[at]) | bound);
    const anvil_instr_t *sum = plan->instrs[source];
    bool add = sum->op == ANVIL_OP_ADD;
    /* An unsigned sum only overflows upward, a difference only downward. */
    uint8_t needed = plan->element->is_signed ? (LV_CLAMP_HIGH | LV_CLAMP_LOW) : add ? LV_CLAMP_HIGH : LV_CLAMP_LOW;
    plan->clamp[index] = bounds;
    plan->clamp_source[index] = source;
    if ((bounds & needed) != needed) {
        plan->classes[index] = LV_BOUND;
        return true;
    }
    plan->saturating[index] = true;
    plan->lane_op[index] = plan->element->is_signed ? (add ? ANVIL_OP_ADD_SAT_S : ANVIL_OP_SUB_SAT_S)
                                                    : (add ? ANVIL_OP_ADD_SAT_U : ANVIL_OP_SUB_SAT_U);
    plan->classes[index] = LV_WIDE;
    return true;
}

static bool set_element(lv_plan *plan, anvil_type_t *type)
{
    if (!plan->element) {
        plan->element = type;
        return true;
    }
    return anvil_types_equal(plan->element, type);
}

/* Whether integer `type` has the lanes' width, whatever its signedness. */
static bool lane_width(const lv_plan *plan, anvil_type_t *type)
{
    return plan->element && anvil_type_is_integer(plan->element) && anvil_type_is_integer(type) && type->size == plan->element->size;
}

/* Lane compares (and the bounds they make) raise the invalid exception on
 * a quiet NaN on some targets, where the scalar ones print quiet compares
 * in a function reading the FP environment
 * (anvil_mir_func_fp_environment_kept): such a function keeps its FP
 * compares scalar. */
static bool compare_stays_scalar(const anvil_instr_t *compare)
{
    return anvil_opt_fp_environment_effect(compare);
}

/* Classifies the instructions of chain[block] (all but its branch). */
static bool classify_block(lv_plan *plan, size_t block)
{
    const anvil_block_t *current = plan->chain[block];
    for (anvil_instr_t *instr = current->first; instr && instr != current->last; instr = instr->next) {
        if (instr == plan->phi)
            continue;  /* an open search's header */
        if (plan->count == LV_BODY_LIMIT)
            return false;
        size_t index = plan->count++;
        plan->instrs[index] = instr;
        plan->block_of[index] = block;
        lv_class_t class;
        switch (instr->op) {
        case ANVIL_OP_NOP:
            class = LV_SKIP;
            break;
        case ANVIL_OP_SEXT:
        case ANVIL_OP_ZEXT:
            if (instr->operands[0] == plan->phi->result)
                class = LV_INDEX;
            else if (operand_class(plan, instr->operands[0]) == LV_VECTOR && lane_width(plan, instr->operands[0]->type))
                class = LV_WIDE;
            else
                return false;
            break;
        case ANVIL_OP_TRUNC:
            if (operand_class(plan, instr->operands[0]) != LV_WIDE || !set_element(plan, instr->result->type))
                return false;
            class = LV_VECTOR;
            break;
        case ANVIL_OP_GEP:
            if (instr->num_operands < 2 || instr->num_operands > LV_GEP_OPERANDS ||
                operand_class(plan, instr->operands[instr->num_operands - 1]) != LV_INDEX || !note_stream(plan, instr, false))
                return false;
            for (size_t operand = 0; operand + 1 < instr->num_operands; operand++) {
                if (in_loop(plan, instr->operands[operand]))
                    return false;
            }
            class = LV_ADDRESS;
            break;
        case ANVIL_OP_LOAD: {
            anvil_instr_t *gep;
            /* Lanes of the other signedness: see extended_for_dots. */
            bool lanes = set_element(plan, instr->result->type) || lane_width(plan, instr->result->type);
            if (instr->memory_access.is_volatile || !lanes || !(gep = lane_address(plan, instr->operands[0], instr->result->type)))
                return false;
            class = LV_VECTOR;
            break;
        }
        case ANVIL_OP_STORE: {
            anvil_instr_t *gep;
            if (instr->memory_access.is_volatile || !set_element(plan, instr->operands[0]->type) ||
                !(gep = lane_address(plan, instr->operands[1], instr->operands[0]->type)) || !lane_operand(plan, instr->operands[0]) ||
                !note_stream(plan, gep, true))
                return false;
            class = LV_STORE;
            break;
        }
        case ANVIL_OP_CMP_EQ:
        case ANVIL_OP_CMP_NE:
        case ANVIL_OP_CMP_LT:
        case ANVIL_OP_CMP_LE:
        case ANVIL_OP_CMP_GT:
        case ANVIL_OP_CMP_GE:
        case ANVIL_OP_CMP_ULT:
        case ANVIL_OP_CMP_ULE:
        case ANVIL_OP_CMP_UGT:
        case ANVIL_OP_CMP_UGE:
        case ANVIL_OP_FCMP:
            if (compare_stays_scalar(instr))
                return false;
            if (clamp_test(plan, instr)) {
                class = LV_BOUND;
                break;
            }
            plan->lane_op[index] = instr->op;
            if (narrow_compare(plan, instr, &plan->lane_op[index])) {
                plan->narrowed[index] = true;
            } else if (!set_element(plan, instr->operands[0]->type) || !lane_operand(plan, instr->operands[0]) ||
                       !lane_operand(plan, instr->operands[1])) {
                return false;
            }
            class = LV_MASK;
            break;
        case ANVIL_OP_SELECT:
            if (operand_class(plan, instr->operands[0]) == LV_BOUND) {
                if (!match_clamp(plan, index, instr))
                    return false;
                continue;
            }
            if (operand_class(plan, instr->operands[0]) != LV_MASK)
                return false;
            bool invariant_arms = !in_loop(plan, instr->operands[1]) && !in_loop(plan, instr->operands[2]);
            if (wide_lanes(plan, instr->operands[1]) && wide_lanes(plan, instr->operands[2]) &&
                !(invariant_arms && (!plan->element || anvil_types_equal(instr->result->type, plan->element)))) {
                /* Choosing between widened lanes is a widened lane (between
                 * two invariants of the lanes' own type, a lane). */
                class = LV_WIDE;
                break;
            }
            if (!set_element(plan, instr->result->type) || !lane_operand(plan, instr->operands[1]) || !lane_operand(plan, instr->operands[2]))
                return false;
            class = LV_VECTOR;
            break;
        case ANVIL_OP_ABS:
            /* |sext(lane)| keeps the lane's wrapping absolute value in its
             * low bits (any other widened operand's sign is not the lane's). */
            if (plan->element && operand_class(plan, instr->operands[0]) == LV_WIDE && instr->operands[0]->data.instr->op == ANVIL_OP_SEXT &&
                instr->result->type->size > plan->element->size) {
                class = LV_WIDE;
                break;
            }
            /* fall through */
        case ANVIL_OP_FMA:
        case ANVIL_OP_FSQRT:
        case ANVIL_OP_CTPOP:
        case ANVIL_OP_CTLZ:
        case ANVIL_OP_CTTZ:
        case ANVIL_OP_BSWAP:
        case ANVIL_OP_FNEG:
        case ANVIL_OP_FABS:
            if (!set_element(plan, instr->result->type))
                return false;
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                if (!lane_operand(plan, instr->operands[operand]))
                    return false;
            }
            class = LV_VECTOR;
            break;
        case ANVIL_OP_SHL:
        case ANVIL_OP_SHR:
        case ANVIL_OP_SAR:
            /* Lane counts, or one invariant count of any integer width. */
            if (!set_element(plan, instr->result->type) || !lane_operand(plan, instr->operands[0]) ||
                (in_loop(plan, instr->operands[1]) ? !lane_operand(plan, instr->operands[1])
                                                   : !anvil_type_is_integer(instr->operands[1]->type)))
                return false;
            class = LV_VECTOR;
            break;
        default:
            if (instr == plan->increment) {
                class = LV_SKIP;
                break;
            }
            if (accumulates_extension(plan, instr)) {
                /* A product it adds (classified a widened operation) is
                 * the accumulation's. */
                for (size_t side = 0; side < 2; side++) {
                    const anvil_instr_t *product = added_product(plan, instr->operands[side]);
                    size_t at = product ? body_index(plan, product->result) : SIZE_MAX;
                    if (at != SIZE_MAX)
                        plan->classes[at] = LV_DOT;
                }
                class = LV_ACCUM;
                break;
            }
            if (narrow_min_max(plan, instr, &plan->lane_op[index])) {
                class = LV_WIDE;
                break;
            }
            if (narrowable(plan, instr)) {
                class = LV_WIDE;
                break;
            }
            if (sign_change(instr) && added_product(plan, instr->operands[0])) {
                class = LV_DOT;
                break;
            }
            if (!lane_arithmetic(instr->op) || instr->num_operands != 2 || !set_element(plan, instr->result->type) ||
                !lane_operand(plan, instr->operands[0]) || !lane_operand(plan, instr->operands[1]))
                return false;
            class = LV_VECTOR;
            break;
        }
        plan->classes[index] = class;
    }
    return true;
}

/* Whether `value` is read by a body instruction other than `allowed` or
 * `also` (either may be NULL). */
static bool read_elsewhere(const lv_plan *plan, const anvil_value_t *value, const anvil_instr_t *allowed, const anvil_instr_t *also)
{
    for (size_t index = 0; index < plan->count; index++) {
        const anvil_instr_t *instr = plan->instrs[index];
        if (instr == allowed || instr == also)
            continue;
        for (size_t operand = 0; operand < instr->num_operands; operand++) {
            if (instr->operands[operand] == value)
                return true;
        }
    }
    for (size_t block = 0; block < plan->chain_count; block++) {
        if (plan->chain[block]->last->num_operands && plan->chain[block]->last->operands[0] == value)
            return true;
    }
    return false;
}

/* min/max written as select(cmp(p, q), p or q, the other): which one. */
static anvil_op_t min_max_reduction(const lv_plan *plan, const anvil_instr_t *select, const anvil_value_t *accumulator)
{
    const anvil_value_t *cond = select->operands[0];
    size_t at = body_index(plan, cond);
    if (at == SIZE_MAX || plan->classes[at] != LV_MASK || !anvil_type_is_integer(plan->element))
        return ANVIL_OP_NOP;
    const anvil_instr_t *compare = plan->instrs[at];
    const anvil_value_t *p = strip_extension(plan, compare->operands[0]), *q = strip_extension(plan, compare->operands[1]);
    if (p != accumulator && q != accumulator)
        return ANVIL_OP_NOP;
    return min_max_reduce(anvil_opt_min_max_of(plan->lane_op[at], p, q, strip_extension(plan, select->operands[1]),
                                               strip_extension(plan, select->operands[2])));
}

/* Whether every body reader of `value` is `core` or `compare`, directly or
 * through a widening extension only they read. */
static bool read_only_by(const lv_plan *plan, const anvil_value_t *value, const anvil_instr_t *core, const anvil_instr_t *compare)
{
    for (size_t index = 0; index < plan->count; index++) {
        const anvil_instr_t *instr = plan->instrs[index];
        if (instr == core || instr == compare)
            continue;
        for (size_t operand = 0; operand < instr->num_operands; operand++) {
            if (instr->operands[operand] != value)
                continue;
            if (!lane_extension(plan, index) || read_elsewhere(plan, instr->result, core, compare))
                return false;
        }
    }
    for (size_t block = 0; block < plan->chain_count; block++) {
        if (plan->chain[block]->last->num_operands && plan->chain[block]->last->operands[0] == value)
            return false;
    }
    return true;
}

/* Each accumulator's update and the reduction that finishes it; nothing
 * else in the body reads the accumulator or its next value. */
static bool match_reductions(lv_plan *plan)
{
    if (plan->num_reductions && plan->chain_count > 1)
        return false;  /* an early exit would resume within a vector */
    for (size_t index = 0; index < plan->num_reductions; index++) {
        lv_reduction *reduction = &plan->reductions[index];
        anvil_instr_t *update = reduction->update;
        size_t at = body_index(plan, update->result);
        const anvil_value_t *accumulator = reduction->phi->result;
        bool accumulates = at != SIZE_MAX && plan->classes[at] == LV_ACCUM;
        if (at == SIZE_MAX || (plan->classes[at] != LV_VECTOR && !accumulates) ||
            (!accumulates && !anvil_types_equal(accumulator->type, plan->element)) || read_elsewhere(plan, update->result, NULL, NULL))
            return false;
        if (accumulates) {
            /* Sums of widened lanes or of their products: every lane adds
             * into some wider one. */
            reduction->lane_side = update->operands[0] == accumulator ? 1 : 0;
            const anvil_instr_t *lane = update->operands[reduction->lane_side]->data.instr;
            const anvil_instr_t *product = added_product(plan, lane->result);
            if (product) {
                if (read_elsewhere(plan, product->result, lane == product ? update : lane, NULL) ||
                    (lane != product && read_elsewhere(plan, lane->result, update, NULL)))
                    return false;
                bool first_zero = product->operands[0]->data.instr->op == ANVIL_OP_ZEXT;
                bool second_zero = product->operands[1]->data.instr->op == ANVIL_OP_ZEXT;
                reduction->accumulate = first_zero && second_zero   ? ANVIL_OP_DOT_ZEXT
                                        : first_zero || second_zero ? ANVIL_OP_DOT_ZEXT_SEXT
                                                                    : ANVIL_OP_DOT_SEXT;
                reduction->swapped = second_zero && !first_zero;
            } else {
                reduction->accumulate = lane->op == ANVIL_OP_ZEXT ? ANVIL_OP_ACCUM_ZEXT : ANVIL_OP_ACCUM_SEXT;
            }
            reduction->reduce = ANVIL_OP_REDUCE_ADD;
            reduction->combine = ANVIL_OP_ADD;
            if (!read_only_by(plan, accumulator, update, NULL))
                return false;
            continue;
        }
        /* A narrow accumulator computed widened, then truncated. */
        anvil_instr_t *core = update;
        if (update->op == ANVIL_OP_TRUNC) {
            core = update->operands[0]->data.instr;
            if (read_elsewhere(plan, core->result, update, NULL))
                return false;
        }
        const anvil_instr_t *compare = NULL;
        reduction->combine = core->op;
        switch (core->op) {
        case ANVIL_OP_ADD: reduction->reduce = ANVIL_OP_REDUCE_ADD; break;
        case ANVIL_OP_AND: reduction->reduce = ANVIL_OP_REDUCE_AND; break;
        case ANVIL_OP_OR: reduction->reduce = ANVIL_OP_REDUCE_OR; break;
        case ANVIL_OP_XOR: reduction->reduce = ANVIL_OP_REDUCE_XOR; break;
        case ANVIL_OP_MUL: reduction->reduce = ANVIL_OP_REDUCE_MUL; break;
        case ANVIL_OP_FADD:
        case ANVIL_OP_FMA:
            /* The lanes' partial sums add in another order; a contracted
             * s + a*b accumulates the products the same way. */
            if (!plan->func->fp_reassociation ||
                (core->op == ANVIL_OP_FMA && (core->operands[2] != accumulator || core->operands[0] == accumulator || core->operands[1] == accumulator)))
                return false;
            reduction->reduce = ANVIL_OP_REDUCE_FADD;
            reduction->combine = ANVIL_OP_FADD;
            break;
        case ANVIL_OP_SELECT:
            reduction->reduce = min_max_reduction(plan, core, accumulator);
            if (reduction->reduce == ANVIL_OP_NOP)
                return false;
            compare = core->operands[0]->data.instr;
            break;
        case ANVIL_OP_SMIN:
        case ANVIL_OP_SMAX:
        case ANVIL_OP_UMIN:
        case ANVIL_OP_UMAX: {
            /* On widened lanes, the lanes' operation (narrow_min_max). */
            size_t core_at = body_index(plan, core->result);
            reduction->combine = core_at != SIZE_MAX && plan->classes[core_at] == LV_WIDE ? plan->lane_op[core_at] : core->op;
            reduction->reduce = min_max_reduce(reduction->combine);
            break;
        }
        default:
            return false;
        }
        if (reduction->reduce != ANVIL_OP_REDUCE_FADD && !anvil_type_is_integer(plan->element))
            return false;
        if (core->op != ANVIL_OP_SELECT && core->op != ANVIL_OP_FMA &&
            (strip_extension(plan, core->operands[0]) == accumulator) == (strip_extension(plan, core->operands[1]) == accumulator))
            return false;
        if (!read_only_by(plan, accumulator, core, compare))
            return false;
    }
    return true;
}

/* Whether the body reads `value` only through zero or sign extensions
 * that feed only dot products (LV_DOT): those give the lanes their
 * signedness, so lanes loaded with the other signedness than the element
 * (a dot product of unsigned by signed bytes) are loaded as elements. */
static bool extended_for_dots(const lv_plan *plan, const anvil_value_t *value)
{
    for (size_t index = 0; index < plan->count; index++) {
        const anvil_instr_t *instr = plan->instrs[index];
        bool extension = instr->op == ANVIL_OP_ZEXT || instr->op == ANVIL_OP_SEXT;
        for (size_t operand = 0; operand < instr->num_operands; operand++) {
            if (instr->operands[operand] != value)
                continue;
            if (!extension)
                return false;
            for (size_t user = 0; user < plan->count; user++) {
                const anvil_instr_t *reader = plan->instrs[user];
                for (size_t read = 0; read < reader->num_operands; read++) {
                    if (reader->operands[read] == instr->result && plan->classes[user] != LV_DOT)
                        return false;
                }
            }
        }
    }
    return true;
}

static bool classify_body(lv_plan *plan)
{
    for (size_t block = 0; block < plan->chain_count; block++) {
        if (!classify_block(plan, block))
            return false;
    }
    for (size_t index = 0; index < plan->count; index++) {
        const anvil_instr_t *instr = plan->instrs[index];
        if (instr->op == ANVIL_OP_LOAD && !anvil_types_equal(instr->result->type, plan->element) && !extended_for_dots(plan, instr->result))
            return false;
    }

    /* Scalar index and address values feed only addresses and accesses. */
    for (size_t index = 0; index < plan->count; index++) {
        anvil_instr_t *instr = plan->instrs[index];
        for (size_t operand = 0; operand < instr->num_operands; operand++) {
            lv_class_t class = operand_class(plan, instr->operands[operand]);
            bool allowed = class == LV_SKIP || class == LV_VECTOR ||
                           (class == LV_MASK && instr->op == ANVIL_OP_SELECT && operand == 0) ||
                           (class == LV_WIDE && (plan->classes[index] == LV_WIDE || plan->classes[index] == LV_ACCUM ||
                                                 plan->classes[index] == LV_DOT || plan->classes[index] == LV_BOUND ||
                                                 instr->op == ANVIL_OP_TRUNC || plan->narrowed[index])) ||
                           (class == LV_DOT && (plan->classes[index] == LV_ACCUM || plan->classes[index] == LV_DOT)) ||
                           /* A clamp's parts feed only its later parts. */
                           (class == LV_BOUND && (plan->classes[index] == LV_BOUND || plan->saturating[index])) ||
                           (class == LV_INDEX && (instr->op == ANVIL_OP_GEP || instr == plan->increment ||
                                                  instr->op == ANVIL_OP_SEXT || instr->op == ANVIL_OP_ZEXT)) ||
                           (class == LV_ADDRESS && ((instr->op == ANVIL_OP_LOAD && operand == 0) ||
                                                    (instr->op == ANVIL_OP_STORE && operand == 1)));
            if (!allowed)
                return false;
        }
    }
    /* An early exit leaves on a comparison of lane values, and nothing is
     * stored: a vector iteration may run lanes past the exit. */
    for (size_t block = 0; block + 1 < plan->chain_count; block++) {
        if (operand_class(plan, plan->chain[block]->last->operands[0]) != LV_MASK)
            return false;
    }
    for (size_t index = 0; plan->chain_count > 1 && index < plan->count; index++) {
        if (plan->classes[index] == LV_STORE)
            return false;
    }
    return plan->element != NULL;
}

/* A body select of 1 or 0 over integer lanes: the vector copy is a mask
 * and 1. */
static bool selects_one(const anvil_value_t *value)
{
    const anvil_instr_t *select = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    return select && select->op == ANVIL_OP_SELECT && select->num_operands == 3 && anvil_type_is_integer(select->result->type) &&
           anvil_opt_is_int_constant(select->operands[1], 1) && anvil_opt_is_int_constant(select->operands[2], 0);
}

/* zext(compare) in the body, read as select(compare, 1, 0), which lanes
 * take (a counted condition: count += a[i] > 0 is a sum of 0/1 lanes).
 * Recorded in `changed` (room for LV_BODY_LIMIT) so that a loop left
 * scalar gets its extensions back. */
static bool masks_as_selects(lv_plan *plan, anvil_instr_t **changed, size_t *count)
{
    *count = 0;
    for (size_t block = 0; block < plan->chain_count; block++) {
        for (anvil_instr_t *instr = plan->chain[block]->first; instr; instr = instr->next) {
            const anvil_value_t *source = instr->op == ANVIL_OP_ZEXT && instr->num_operands == 1 ? instr->operands[0] : NULL;
            const anvil_instr_t *compare = source && source->kind == ANVIL_VAL_INSTR ? source->data.instr : NULL;
            if (!compare || !compare->result || compare->result->type->kind != ANVIL_TYPE_I1 || !in_loop(plan, source) ||
                !anvil_type_is_integer(instr->result->type) || *count == LV_BODY_LIMIT)
                continue;
            anvil_value_t *one = anvil_opt_make_const_int(plan->ctx, instr->result->type, 1);
            anvil_value_t *zero = anvil_opt_make_const_int(plan->ctx, instr->result->type, 0);
            if (!one || !zero || !anvil_instr_reserve_operands(instr, 3))
                return false;
            instr->op = ANVIL_OP_SELECT;
            instr->operands[1] = one;
            instr->operands[2] = zero;
            instr->num_operands = 3;
            changed[(*count)++] = instr;
        }
    }
    return true;
}

static void selects_as_masks(anvil_instr_t **changed, size_t count)
{
    for (size_t index = 0; index < count; index++) {
        changed[index]->op = ANVIL_OP_ZEXT;
        changed[index]->num_operands = 1;
    }
}

/* The body's blocks from the header's in-loop successor: each either the
 * latch (back to the header) or a two-way branch whose other edge leaves
 * the loop; each entered only from the one before. */
static bool match_chain(lv_plan *plan, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, anvil_block_t *first)
{
    anvil_block_t *block = first;
    for (;;) {
        size_t index = anvil_opt_cfg_index(cfg, block);
        if (block == plan->header || plan->chain_count == LV_CHAIN_LIMIT || index == SIZE_MAX ||
            cfg->predecessor_offsets[index + 1] - cfg->predecessor_offsets[index] != 1 || !block->last)
            return false;
        plan->chain[plan->chain_count] = block;
        anvil_instr_t *branch = block->last;
        if (branch->op == ANVIL_OP_BR) {
            plan->chain_count++;
            return branch->true_block == plan->header;
        }
        if (branch->op != ANVIL_OP_BR_COND)
            return false;
        bool true_stays = anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, branch->true_block));
        bool false_stays = anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, branch->false_block));
        if (true_stays == false_stays)
            return false;
        plan->exit_on_true[plan->chain_count++] = !true_stays;
        block = true_stays ? branch->true_block : branch->false_block;
    }
}

/* The loop shape, its induction variable and its trip condition. */
static bool match_loop(lv_plan *plan, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t index)
{
    const anvil_loop_info_t *loop = &loops->loops[index];
    if (loop->latch_count != 1 || loop->preheader == SIZE_MAX)
        return false;
    plan->header = cfg->blocks[loop->header];
    plan->preheader = cfg->blocks[loop->preheader];
    if (plan->header->vectorized || !plan->preheader->last || plan->preheader->last->op != ANVIL_OP_BR)
        return false;

    /* PHIs (the index and accumulators), the trip test and its branch. */
    anvil_instr_t *compare = anvil_opt_after_phis(plan->header->first);
    anvil_instr_t *branch = compare ? compare->next : NULL;
    if (!compare || compare == plan->header->first || !branch || branch != plan->header->last || branch->op != ANVIL_OP_BR_COND ||
        branch->operands[0] != compare->result || compare->num_operands != 2)
        return false;
    if (!match_chain(plan, cfg, loops, index, branch->true_block) || loop->member_count != plan->chain_count + 1 ||
        loop->exit_edge_count != plan->chain_count)
        return false;

    anvil_instr_t *phi = NULL;
    for (anvil_instr_t *candidate = plan->header->first; candidate != compare; candidate = candidate->next) {
        anvil_value_t *start = NULL, *next = NULL;
        if (candidate->num_phi_incoming != 2)
            return false;
        for (size_t item = 0; item < 2; item++) {
            if (candidate->phi_blocks[item] == plan->preheader)
                start = candidate->operands[item];
            else if (candidate->phi_blocks[item] == latch(plan))
                next = candidate->operands[item];
        }
        if (!start || !next || next->kind != ANVIL_VAL_INSTR)
            return false;
        bool tested = compare->operands[0] == candidate->result || compare->operands[1] == candidate->result;
        if (tested && !phi) {
            phi = candidate;
            plan->start = start;
            plan->increment = next->data.instr;
        } else if (plan->num_reductions < LV_REDUCTION_LIMIT) {
            plan->reductions[plan->num_reductions++] =
                (lv_reduction){.phi = candidate, .update = next->data.instr, .init = start, .accumulate = ANVIL_OP_NOP, .halved = ANVIL_OP_NOP};
        } else {
            return false;
        }
    }
    if (!phi)
        return false;

    anvil_type_t *index_type = phi->result->type;
    if (index_type->kind != ANVIL_TYPE_I32 && index_type->kind != ANVIL_TYPE_I64 && index_type->kind != ANVIL_TYPE_U32 &&
        index_type->kind != ANVIL_TYPE_U64)
        return false;
    anvil_instr_t *increment = plan->increment;
    if (increment->op != ANVIL_OP_ADD || increment->parent != latch(plan) ||
        !((increment->operands[0] == phi->result && anvil_opt_is_int_constant(increment->operands[1], 1)) ||
          (increment->operands[1] == phi->result && anvil_opt_is_int_constant(increment->operands[0], 1))))
        return false;

    /* i < n, i u< n, i != n, or the same with the operands swapped. */
    anvil_value_t *left = compare->operands[0], *right = compare->operands[1];
    switch (compare->op) {
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_ULT:
        plan->limit = left == phi->result ? right : NULL;
        plan->bounded = true;
        break;
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_UGT:
        plan->limit = right == phi->result ? left : NULL;
        plan->bounded = true;
        break;
    case ANVIL_OP_CMP_NE:
        plan->limit = left == phi->result ? right : right == phi->result ? left : NULL;
        break;
    default:
        return false;
    }
    if (!plan->limit || in_loop(plan, plan->limit) || !anvil_types_equal(plan->limit->type, index_type))
        return false;
    plan->phi = phi;
    plan->compare = compare;
    return true;
}

/* An open search: no trip test, the header leaving on a lane condition,
 *
 *     header: i = phi [start, preheader], [i + 1, latch]
 *             ... c, a comparison of lanes of base[i] ...
 *             br c, latch, exit   (or exit, latch)
 *     latch:  i + 1; br header
 *
 * matched as an early-exit chain of the header and the latch. */
static bool match_open_loop(lv_plan *plan, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t index)
{
    const anvil_loop_info_t *loop = &loops->loops[index];
    if (loop->latch_count != 1 || loop->preheader == SIZE_MAX || loop->member_count != 2 || loop->exit_edge_count != 1)
        return false;
    plan->header = cfg->blocks[loop->header];
    plan->preheader = cfg->blocks[loop->preheader];
    anvil_instr_t *branch = plan->header->last;
    if (plan->header->vectorized || !plan->preheader->last || plan->preheader->last->op != ANVIL_OP_BR || !branch ||
        branch->op != ANVIL_OP_BR_COND)
        return false;
    bool true_stays = anvil_loop_contains(loops, index, anvil_opt_cfg_index(cfg, branch->true_block));
    bool false_stays = anvil_loop_contains(loops, index, anvil_opt_cfg_index(cfg, branch->false_block));
    anvil_block_t *body = true_stays ? branch->true_block : branch->false_block;
    size_t body_at = anvil_opt_cfg_index(cfg, body);
    if (true_stays == false_stays || body == plan->header || body_at == SIZE_MAX || !body->last || body->last->op != ANVIL_OP_BR ||
        body->last->true_block != plan->header || cfg->predecessor_offsets[body_at + 1] - cfg->predecessor_offsets[body_at] != 1)
        return false;
    plan->chain[0] = plan->header;
    plan->exit_on_true[0] = !true_stays;
    plan->chain[1] = body;
    plan->chain_count = 2;

    /* The index, the header's only PHI. */
    anvil_instr_t *phi = plan->header->first;
    if (!phi || phi->op != ANVIL_OP_PHI || phi->num_phi_incoming != 2 || (phi->next && phi->next->op == ANVIL_OP_PHI))
        return false;
    anvil_value_t *start = NULL, *next = NULL;
    for (size_t item = 0; item < 2; item++) {
        if (phi->phi_blocks[item] == plan->preheader)
            start = phi->operands[item];
        else if (phi->phi_blocks[item] == body)
            next = phi->operands[item];
    }
    anvil_type_t *index_type = phi->result->type;
    if (!start || !next || next->kind != ANVIL_VAL_INSTR ||
        (index_type->kind != ANVIL_TYPE_I32 && index_type->kind != ANVIL_TYPE_I64 && index_type->kind != ANVIL_TYPE_U32 &&
         index_type->kind != ANVIL_TYPE_U64))
        return false;
    anvil_instr_t *increment = next->data.instr;
    if (increment->op != ANVIL_OP_ADD || increment->parent != body ||
        !((increment->operands[0] == phi->result && anvil_opt_is_int_constant(increment->operands[1], 1)) ||
          (increment->operands[1] == phi->result && anvil_opt_is_int_constant(increment->operands[0], 1))))
        return false;
    plan->phi = phi;
    plan->start = start;
    plan->increment = increment;
    plan->open = true;
    return true;
}

/* The cost of one scalar operation in the cost hook's units: a bit count
 * or byte swap by the route it lowers by (anvil_bit_operation_cost), the
 * target's price for the other operations it prices on single values
 * (FMA, FSQRT, ABS). */
static unsigned scalar_cost(lv_plan *plan, const anvil_instr_t *instr)
{
    unsigned target = 0;
    if (instr->result && anvil_type_is_integer(instr->result->type))
        target = anvil_bit_operation_cost(plan->ctx, instr->op, anvil_type_bit_width(instr->result->type));
    if (instr->result && !target)
        target = anvil_vector_shape_cost(plan->ctx, instr->op, instr->result->type, ANVIL_VECTOR_SHAPE_SCALAR);
    if (target)
        return target;
    switch (instr->op) {
    case ANVIL_OP_NOP:
    case ANVIL_OP_GEP:     /* folded into the access */
    case ANVIL_OP_SEXT:
    case ANVIL_OP_ZEXT:
    case ANVIL_OP_TRUNC:
        return 0;
    case ANVIL_OP_FDIV:
        return 4;
    default:
        return 1;
    }
}

/* A shift by an invariant count: the target's scalar-count form, or a
 * splat of the count (of the lanes' type) and per-lane counts. */
static unsigned invariant_shift_cost(lv_plan *plan, size_t index, anvil_type_t *vector)
{
    anvil_instr_t *instr = plan->instrs[index];
    unsigned uniform = anvil_vector_shape_cost(plan->ctx, instr->op, vector, ANVIL_VECTOR_SHAPE_UNIFORM);
    if (uniform) {
        plan->uniform[index] = true;
        return uniform;
    }
    unsigned splat = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SPLAT, vector);
    unsigned lanes = anvil_vector_operation_cost(plan->ctx, instr->op, vector);
    if (!splat || !lanes || !anvil_types_equal(instr->operands[1]->type, vector->data.vector.element))
        return 0;
    plan->splat_cost += splat;
    return lanes;
}

/* The vector type of one part (mixed widths; a product's widened factors) of a value of lane type
 * `type` (NULL on allocation failure). */
static anvil_type_t *part_vector(const lv_plan *plan, anvil_type_t *type)
{
    return anvil_type_vector(plan->ctx, type, plan->lanes * plan->element->size / type->size);
}

/* The lanes of twice the plan's lane width, half as many (a product's
 * factors widened once). */
static anvil_type_t *doubled_lanes(const lv_plan *plan)
{
    return part_vector(plan, anvil_type_int_of_width(plan->ctx, (unsigned)plan->element->size * 8 * 2, true));
}

/* Whether the factors of dot product `product` are one lane extended alike
 * (a square): the halved form widens it once. */
static bool square_of_lane(const anvil_instr_t *product)
{
    const anvil_instr_t *x = product->operands[0]->data.instr, *y = product->operands[1]->data.instr;
    return x->op == y->op && x->operands[0] == y->operands[0];
}

/* The cost of widening a vector by `cast` into the two halves of type
 * `vector` (WIDEN_LOW and WIDEN_HIGH), 0 when the target lacks either. */
static unsigned widen_cost(const lv_plan *plan, anvil_op_t cast, anvil_type_t *vector)
{
    unsigned low = anvil_vector_shape_cost(plan->ctx, cast, vector, ANVIL_VECTOR_SHAPE_WIDEN_LOW);
    unsigned high = anvil_vector_shape_cost(plan->ctx, cast, vector, ANVIL_VECTOR_SHAPE_WIDEN_HIGH);
    return low && high ? low + high : 0;
}

/* The cost of a product accumulation at four times the lanes' width as two
 * at twice it, with `halved` set (0: the target lacks a step): each factor
 * widened by its extension into two halves, whose values fit the halves'
 * signed lanes, so DOT_SEXT sums them exactly (DOT_ZEXT too where both are
 * zero-extended), the cheaper of the two. */
static unsigned halved_dot_cost(lv_plan *plan, lv_reduction *reduction, anvil_type_t *vector, bool *failed)
{
    reduction->halved = ANVIL_OP_NOP;
    anvil_type_t *half = doubled_lanes(plan);
    if (!half) {
        *failed = true;
        return 0;
    }
    const anvil_instr_t *product = added_product(plan, reduction->update->operands[reduction->lane_side]);
    unsigned widen = 0;
    for (size_t factor = 0; factor < 2; factor++) {
        if (factor && square_of_lane(product))
            break;
        unsigned cost = widen_cost(plan, product->operands[factor]->data.instr->op, half);
        if (!cost)
            return 0;
        widen += cost;
    }
    unsigned best = 0;
    const anvil_op_t sums[] = {ANVIL_OP_DOT_SEXT, ANVIL_OP_DOT_ZEXT};
    for (size_t at = 0; at < (reduction->accumulate == ANVIL_OP_DOT_ZEXT ? 2u : 1u); at++) {
        unsigned step = anvil_vector_shape_cost(plan->ctx, sums[at], vector, ANVIL_VECTOR_SHAPE_WIDEN2);
        if (step && (!best || 2 * step < best)) {
            best = 2 * step;
            reduction->halved = sums[at];
        }
    }
    return best ? best + widen : 0;
}

/* The accumulator vector of an LV_ACCUM reduction: the narrowest integer
 * lanes at least as wide as the scalar accumulator (summing modulo a wider
 * width truncates to the same value) the target accumulates the lanes
 * into; a product at four times the lanes' width directly or halved,
 * whichever costs less. */
static anvil_pass_result_t choose_accumulator(lv_plan *plan, lv_reduction *reduction)
{
    anvil_type_t *scalar = reduction->phi->result->type;
    unsigned element_bits = (unsigned)plan->element->size * 8;
    for (unsigned bits = (unsigned)scalar->size * 8; bits <= 64; bits *= 2) {
        unsigned ratio = bits / element_bits;
        anvil_type_t *lane = anvil_type_int_of_width(plan->ctx, bits, scalar->is_signed);
        size_t lanes = plan->vector->size * 8 / bits;
        if (!lane || (ratio != 2 && ratio != 4 && ratio != 8) || lanes < 2)
            continue;
        anvil_type_t *vector = anvil_type_vector(plan->ctx, lane, lanes);
        if (!vector)
            return ANVIL_PASS_RUN_ERROR;
        unsigned cost = anvil_vector_shape_cost(plan->ctx, reduction->accumulate, vector, anvil_vector_widen_shape(ratio));
        reduction->halved = ANVIL_OP_NOP;
        if (anvil_op_is_dot(reduction->accumulate) && ratio == 4) {
            bool failed = false;
            lv_reduction halved = *reduction;
            unsigned split = halved_dot_cost(plan, &halved, vector, &failed);
            if (failed)
                return ANVIL_PASS_RUN_ERROR;
            if (split && (!cost || split < cost)) {
                cost = split;
                reduction->halved = halved.halved;
            }
        }
        if (cost) {
            reduction->vector = vector;
            reduction->cost = cost;
            return ANVIL_PASS_RUN_CHANGED;
        }
    }
    return ANVIL_PASS_RUN_UNCHANGED;
}

static lv_reduction *reduction_of(lv_plan *plan, const anvil_instr_t *update)
{
    for (size_t index = 0; index < plan->num_reductions; index++) {
        if (plan->reductions[index].update == update)
            return &plan->reductions[index];
    }
    return NULL;
}

/* The vector a reduction accumulates in. */
static anvil_type_t *accumulator_vector(const lv_plan *plan, const lv_reduction *reduction)
{
    return reduction->vector ? reduction->vector : plan->vector;
}

/* A stream into a read-only global (a table): no store may reach it. */
static bool read_only_stream(const lv_plan *plan, size_t stream)
{
    const anvil_instr_t *gep = plan->streams[stream];
    return !plan->stored[stream] && anvil_memory_read_only(gep->result);
}

/* The stream an access of the body goes through, or SIZE_MAX. */
static size_t stream_of(const lv_plan *plan, const anvil_instr_t *access)
{
    bool store = access->op == ANVIL_OP_STORE;
    const anvil_instr_t *gep = lane_address(plan, access->operands[store ? 1 : 0], store ? access->operands[0]->type : access->result->type);
    for (size_t stream = 0; gep && stream < plan->num_streams; stream++) {
        if (same_stream(plan->streams[stream], gep))
            return stream;
    }
    return SIZE_MAX;
}

/* Whether the alias classes order two streams (anvil_alias_classes_disjoint): one of them only read, each of its
 * loads before every store of the other in the body, of a class disjoint from theirs.  The vector code keeps the
 * body's order of operations for every copy's lanes, so it moves only those loads above stores of earlier iterations,
 * which a load of a disjoint class does not read; a store never moves above a load or another store. */
static bool classes_order_streams(const lv_plan *plan, size_t a, size_t b)
{
    if (plan->stored[a] == plan->stored[b])
        return false;
    size_t written = plan->stored[a] ? a : b;
    size_t read = written == a ? b : a;
    for (size_t store = 0; store < plan->count; store++) {
        const anvil_instr_t *write = plan->instrs[store];
        if (write->op != ANVIL_OP_STORE || stream_of(plan, write) != written)
            continue;
        for (size_t load = 0; load < plan->count; load++) {
            const anvil_instr_t *access = plan->instrs[load];
            if (access->op == ANVIL_OP_LOAD && stream_of(plan, access) == read &&
                (load > store || !anvil_alias_classes_disjoint(write->memory_access.alias_class, access->memory_access.alias_class)))
                return false;
        }
    }
    return true;
}

/* Two streams need a run-time overlap test when one writes, neither reads
 * memory nothing writes, both may lie in one object, and the alias classes
 * leave their order open. */
static bool needs_overlap_check(const lv_plan *plan, size_t a, size_t b)
{
    return (plan->stored[a] || plan->stored[b]) && !read_only_stream(plan, a) && !read_only_stream(plan, b) &&
           !anvil_memory_distinct_objects(plan->streams[a]->result, plan->streams[b]->result) && !classes_order_streams(plan, a, b);
}

/* An extension of lane data or the truncation back to the lanes. */
static bool lane_identity(const lv_plan *plan, size_t index)
{
    return lane_extension(plan, index) || (plan->classes[index] == LV_VECTOR && plan->instrs[index]->op == ANVIL_OP_TRUNC);
}

/* The cost of a masked iteration (build_tail): the vector body with masked
 * accesses, its lane count and, for the mask form or for reductions, the
 * lane mask (the lane numbers compared with the count) and a select per
 * reduction (keeping the accumulator's lanes past the count, or zeroing an
 * accumulated lane there), with the remaining count's update and each masked
 * access's own address.  The accesses take the count (UNIFORM) or the
 * mask (LANES), whichever the target prices lower.  None for early exits,
 * open searches and mixed widths, or where an access has no masked form. */
static void price_tail(lv_plan *plan)
{
    plan->tail_cost = 0;
    anvil_type_t *mask = anvil_type_vector_mask(plan->ctx, plan->vector);
    if (plan->chain_count > 1 || plan->open || plan->mixed || !mask)
        return;
    unsigned plain = 0, by_count = 0, by_mask = 0, accesses = 0;
    bool count_form = true, mask_form = true;
    for (size_t index = 0; index < plan->count; index++) {
        bool store = plan->classes[index] == LV_STORE;
        if (!store && (plan->classes[index] != LV_VECTOR || plan->instrs[index]->op != ANVIL_OP_LOAD))
            continue;
        anvil_op_t op = store ? ANVIL_OP_MASKED_STORE : ANVIL_OP_MASKED_LOAD;
        unsigned counted = anvil_vector_shape_cost(plan->ctx, op, plan->vector, ANVIL_VECTOR_SHAPE_UNIFORM);
        unsigned masked = anvil_vector_shape_cost(plan->ctx, op, plan->vector, ANVIL_VECTOR_SHAPE_LANES);
        plain += anvil_vector_operation_cost(plan->ctx, store ? ANVIL_OP_STORE : ANVIL_OP_LOAD, plan->vector);
        by_count += counted;
        by_mask += masked;
        accesses++;
        count_form = count_form && counted;
        mask_form = mask_form && masked;
    }
    unsigned splat = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SPLAT, mask);
    unsigned compare = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_CMP_GT, mask);
    unsigned build = splat && compare ? splat + compare + LV_MASK_BUILD : 0;
    unsigned keep = 0;
    for (size_t index = 0; index < plan->num_reductions; index++) {
        const lv_reduction *reduction = &plan->reductions[index];
        anvil_type_t *kept = reduction->accumulate != ANVIL_OP_NOP ? plan->vector : accumulator_vector(plan, reduction);
        unsigned select = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SELECT, kept);
        if (!select)
            return;
        keep += select;
    }
    bool needs_mask = plan->num_reductions > 0;
    count_form = count_form && (!needs_mask || build);
    mask_form = mask_form && build;
    if (!count_form && !mask_form)
        return;
    unsigned counted = by_count + (needs_mask ? build : 0), masked = by_mask + build;
    plan->tail_count = count_form && (!mask_form || counted <= masked);
    plan->tail_mask = !plan->tail_count || needs_mask;
    plan->tail_cost = plan->vector_cost - plain + (plan->tail_count ? counted : masked) + keep + LV_TAIL_COUNT + LV_TAIL_STEP + LV_TAIL_LATCH +
                      LV_TAIL_INDEX + accesses * LV_TAIL_ADDRESS;
}

/* RUN_CHANGED when the target can run every operation on vectors of
 * `bytes`, with the vector type and the per-iteration costs of both loops
 * at that width in `plan`. */
static anvil_pass_result_t vector_costs(lv_plan *plan, size_t bytes)
{
    size_t size = plan->element->size;
    if (!size || size > bytes / 2 || bytes % size)
        return ANVIL_PASS_RUN_UNCHANGED;
    if (anvil_type_is_floating(plan->element) && !plan->func->fp_vectorization)
        return ANVIL_PASS_RUN_UNCHANGED;
    plan->lanes = bytes / size;
    plan->vector = anvil_type_vector(plan->ctx, plan->element, plan->lanes);
    if (!plan->vector)
        return ANVIL_PASS_RUN_ERROR;
    plan->splat_cost = 0;
    memset(plan->uniform, 0, sizeof(plan->uniform));
    for (size_t index = 0; index < plan->num_reductions; index++) {
        plan->reductions[index].vector = NULL;
        plan->reductions[index].cost = 0;
    }

    for (size_t index = 0; index < plan->num_reductions; index++) {
        anvil_pass_result_t chosen = plan->reductions[index].accumulate != ANVIL_OP_NOP ? choose_accumulator(plan, &plan->reductions[index])
                                                                                        : ANVIL_PASS_RUN_CHANGED;
        if (chosen != ANVIL_PASS_RUN_CHANGED)
            return chosen;
    }

    plan->scalar_cost = plan->vector_cost = LV_LOOP_OVERHEAD;
    for (size_t index = 0; index < plan->count; index++) {
        anvil_instr_t *instr = plan->instrs[index];
        lv_class_t class = plan->classes[index];
        if (class == LV_SKIP)
            continue;
        plan->scalar_cost += scalar_cost(plan, instr);
        if (class == LV_ACCUM) {
            plan->vector_cost += reduction_of(plan, instr)->cost;
            continue;
        }
        if (plan->saturating[index]) {
            unsigned cost = anvil_vector_operation_cost(plan->ctx, plan->lane_op[index], plan->vector);
            if (!cost)
                return ANVIL_PASS_RUN_UNCHANGED;
            plan->vector_cost += cost;
            continue;
        }
        /* Widening and truncating lane data are identities on the lanes. */
        if ((class != LV_VECTOR && class != LV_STORE && class != LV_WIDE && class != LV_MASK) || lane_identity(plan, index))
            continue;
        anvil_op_t lane_op = class == LV_MASK ? plan->lane_op[index] : instr->op;
        unsigned cost = anvil_op_has(instr->op, ANVIL_OPF_COUNT) && !in_loop(plan, instr->operands[1]) ? invariant_shift_cost(plan, index, plan->vector)
                        : lane_op == ANVIL_OP_ABS                                                     ? anvil_opt_abs_lanes_cost(plan->ctx, plan->vector)
                                                                                                      : anvil_vector_operation_cost(plan->ctx, lane_op, plan->vector);
        if (!cost)
            return ANVIL_PASS_RUN_UNCHANGED;
        plan->vector_cost += cost;
        /* Invariant lane operands are broadcast once, before the loop. */
        size_t first = instr->op == ANVIL_OP_LOAD ? instr->num_operands : instr->op == ANVIL_OP_SELECT ? 1 : 0;
        size_t last = instr->op == ANVIL_OP_STORE || anvil_op_has(instr->op, ANVIL_OPF_COUNT) ? 1 : instr->num_operands;
        for (size_t operand = first; operand < last; operand++) {
            if (in_loop(plan, instr->operands[operand]))
                continue;
            unsigned splat = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SPLAT, plan->vector);
            if (!splat)
                return ANVIL_PASS_RUN_UNCHANGED;
            plan->splat_cost += splat;
        }
    }

    /* Accumulators: an identity broadcast before the loop, and after it the
     * reduction of the lanes and its combination with the start value. */
    for (size_t index = 0; index < plan->num_reductions; index++) {
        anvil_type_t *vector = accumulator_vector(plan, &plan->reductions[index]);
        unsigned reduce = anvil_vector_operation_cost(plan->ctx, plan->reductions[index].reduce, vector);
        unsigned splat = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SPLAT, vector);
        if (!reduce || !splat)
            return ANVIL_PASS_RUN_UNCHANGED;
        plan->splat_cost += splat + reduce + 1;
    }

    /* An early exit tests whether any lane leaves: the leaving comparison
     * (inverted when the false edge leaves), the OR of its mask and a
     * branch.  Lanes past the leaving one are read too, so the target must
     * guarantee that an aligned vector cannot fault where one of its bytes
     * is readable (the vector loop runs only on aligned streams). */
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(plan->ctx);
    if (plan->chain_count > 1 && (!arch || arch->access_fault_granularity < bytes))
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_type_t *mask = plan->chain_count > 1 ? anvil_type_vector_mask(plan->ctx, plan->vector) : NULL;
    if (plan->chain_count > 1 && !mask)
        return ANVIL_PASS_RUN_ERROR;
    for (size_t block = 0; block + 1 < plan->chain_count; block++) {
        size_t position = body_index(plan, plan->chain[block]->last->operands[0]);
        const anvil_instr_t *compare = plan->instrs[position];
        anvil_op_t op;
        anvil_fcmp_pred_t pred;
        unsigned inverse = 0;
        if (!plan->exit_on_true[block]) {
            if (!anvil_opt_inverse_compare(plan->lane_op[position], compare->fcmp_pred, &op, &pred) ||
                !(inverse = anvil_vector_operation_cost(plan->ctx, op, plan->vector)))
                return ANVIL_PASS_RUN_UNCHANGED;
        }
        unsigned reduce = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_REDUCE_OR, mask);
        if (!reduce)
            return ANVIL_PASS_RUN_UNCHANGED;
        plan->scalar_cost += LV_EXIT_COST;
        plan->vector_cost += inverse + reduce + 1 + LV_EXIT_COST;
    }
    /* An open search reads one stream, element-aligned in aligned vectors:
     * lanes before the start are masked by comparing lane numbers (a
     * constant vector) with their count, and every vector's leaving lanes
     * are ANDed with that mask. */
    if (plan->open) {
        size_t size = plan->element->size;
        if (plan->num_streams != 1 || plan->stored[0] || plan->num_reductions || !anvil_type_is_integer(plan->element) || !size ||
            (size & (size - 1)) || !mask)
            return ANVIL_PASS_RUN_UNCHANGED;
        unsigned keep = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_AND, mask);
        unsigned lanes = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_CMP_GE, mask);
        unsigned splat = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SPLAT, mask);
        if (!keep || !lanes || !splat)
            return ANVIL_PASS_RUN_UNCHANGED;
        plan->vector_cost += keep;
        plan->splat_cost += lanes + 2 * splat + LV_CHECK_COST;
    }
    price_tail(plan);
    return ANVIL_PASS_RUN_CHANGED;
}

/* The trip count when start and limit are constants. */
static bool constant_trips(const lv_plan *plan, uint64_t *trips)
{
    if (!plan->limit || plan->start->kind != ANVIL_VAL_CONST_INT || plan->limit->kind != ANVIL_VAL_CONST_INT)
        return false;
    int64_t start = plan->start->data.i, limit = plan->limit->data.i;
    *trips = limit > start ? (uint64_t)(limit - start) : 0;
    return true;
}

/* The values follows_index visited, each at most once (PHIs form cycles). */
typedef struct {
    const anvil_value_t *seen[LV_FOLLOW_STEPS];
    size_t count;
} lv_walk;

/* The source of `value` when it is an integer cast (SEXT, ZEXT, TRUNC),
 * else NULL. */
static const anvil_value_t *resized_from(const anvil_value_t *value)
{
    if (value->kind != ANVIL_VAL_INSTR || !value->data.instr)
        return NULL;
    anvil_op_t op = value->data.instr->op;
    return op == ANVIL_OP_SEXT || op == ANVIL_OP_ZEXT || op == ANVIL_OP_TRUNC ? value->data.instr->operands[0] : NULL;
}

/* Whether `value` is `index`, or follows from it through PHIs, integer
 * casts and steps by a constant, visiting at most LV_FOLLOW_STEPS values. */
static bool follows_index(const anvil_value_t *value, const anvil_value_t *index, lv_walk *walk)
{
    if (value == index)
        return true;
    if (walk->count == LV_FOLLOW_STEPS || value->kind != ANVIL_VAL_INSTR || !value->data.instr)
        return false;
    for (size_t at = 0; at < walk->count; at++) {
        if (walk->seen[at] == value)
            return false;
    }
    walk->seen[walk->count++] = value;
    const anvil_value_t *source = resized_from(value);
    if (source)
        return follows_index(source, index, walk);
    const anvil_instr_t *instr = value->data.instr;
    switch (instr->op) {
    case ANVIL_OP_PHI:
        for (size_t incoming = 0; incoming < instr->num_phi_incoming; incoming++) {
            if (follows_index(instr->operands[incoming], index, walk))
                return true;
        }
        return false;
    case ANVIL_OP_ADD:
    case ANVIL_OP_SUB:
        return (instr->operands[1]->kind == ANVIL_VAL_CONST_INT && follows_index(instr->operands[0], index, walk)) ||
               (instr->op == ANVIL_OP_ADD && instr->operands[0]->kind == ANVIL_VAL_CONST_INT && follows_index(instr->operands[1], index, walk));
    default:
        return false;
    }
}

/* Whether an open search resumes a position its enclosing loop carries:
 * its start (through integer casts) is a PHI that the search's own final
 * index reaches again (a partition's scans, a tokenizer's scan of the next
 * token), so its entries share one range and each runs a few iterations.
 * A counted loop's limit bounds each entry instead (a loop over chunks). */
static bool resumes_position(const lv_plan *plan)
{
    if (!plan->open)
        return false;
    const anvil_value_t *start = plan->start;
    while (resized_from(start))
        start = resized_from(start);
    if (start->kind != ANVIL_VAL_INSTR || !start->data.instr || start->data.instr->op != ANVIL_OP_PHI)
        return false;
    lv_walk walk = {.count = 0};
    return follows_index(start, plan->phi->result, &walk);
}

/* The vector body copies per iteration (one until interleave chose). */
static size_t copies_of(const lv_plan *plan)
{
    return plan->interleave ? plan->interleave : 1;
}

/* The trip counts the loop is priced over, each as likely: the constant
 * one; for a vector loop's remainder 0 to the most it may run; for an open
 * search resuming a position (resumes_position) a few; otherwise the
 * assumed count plus any remainder of one vector step (an open search has
 * none), or, comparing widths (`widths`), the assumed count alone: a range
 * of each width's own step would price a wider vector over longer loops
 * with a larger remainder, and an unknown count is not known to be short. */
static void trip_range(const lv_plan *plan, bool widths, uint64_t *low, uint64_t *high)
{
    uint64_t trips;
    if (plan->header->remainder_trips) {
        *low = 0;
        *high = plan->header->remainder_trips;
    } else if (constant_trips(plan, &trips)) {
        *low = *high = trips;
    } else if (resumes_position(plan)) {
        *low = *high = LV_RESUMED_TRIPS;
    } else {
        *low = LV_ASSUMED_TRIPS;
        *high = LV_ASSUMED_TRIPS + (plan->open || widths ? 0 : plan->lanes * copies_of(plan) - 1);
    }
}

/* The run-time work before the vector loop: its end, broadcasts and
 * reductions, and the overlap and alignment checks; for an epilogue
 * (`epilogue`, or a header a vector loop left its remainder,
 * `remainder_trips`), which takes the vector loop's checks, its entry
 * instead (LV_EPILOGUE_ENTRY). */
static uint64_t vector_setup(const lv_plan *plan, bool epilogue)
{
    uint64_t setup = LV_SETUP_COST + plan->splat_cost;
    if (epilogue || plan->header->remainder_trips)
        return setup + LV_EPILOGUE_ENTRY;
    for (size_t a = 0; a < plan->num_streams; a++) {
        for (size_t b = a + 1; b < plan->num_streams; b++)
            setup += needs_overlap_check(plan, a, b) ? LV_CHECK_COST : 0;
        setup += plan->chain_count > 1 ? LV_CHECK_COST : 0;  /* alignment */
    }
    return setup;
}

/* The masked tail's entry: with several body copies, their accumulators
 * combined lane by lane first.  UINT64_MAX where that has no vector form. */
static uint64_t tail_entry(const lv_plan *plan)
{
    uint64_t entry = LV_TAIL_ENTRY;
    for (size_t index = 0; copies_of(plan) > 1 && index < plan->num_reductions; index++) {
        const lv_reduction *reduction = &plan->reductions[index];
        unsigned combine = anvil_vector_operation_cost(plan->ctx, reduction->combine, accumulator_vector(plan, reduction));
        if (!combine)
            return UINT64_MAX;
        entry += (copies_of(plan) - 1) * combine;
    }
    return entry;
}

/* The cost of the `rest` iterations (fewer than one vector step) a vector
 * loop leaves to `remainder` (`width`: an epilogue's). */
static uint64_t remainder_cost(const lv_plan *plan, lv_remainder_t remainder, const lv_width *width, uint64_t entry, uint64_t rest)
{
    switch (remainder) {
    case LV_REMAINDER_MASKED:
        return rest ? entry + (rest + plan->lanes - 1) / plan->lanes * plan->tail_cost : LV_TAIL_SKIP;
    case LV_REMAINDER_NARROWER:
        return width->setup + rest / width->lanes * width->vector_cost + rest % width->lanes * plan->scalar_cost;
    default:
        return rest * plan->scalar_cost;
    }
}

/* The expected cost of the vector loop, its setup and its remainder over
 * the trip counts of trip_range (`widths`: those comparing widths), at the
 * width vector_costs priced, with
 * the cheapest remainder: the scalar loop, a masked tail (price_tail), or
 * an epilogue at a narrower width priced before.  The remainder chosen in
 * `chosen` and an epilogue's width in `bytes`, where they are not NULL. */
static uint64_t vector_total(const lv_plan *plan, bool widths, lv_remainder_t *chosen, size_t *bytes)
{
    uint64_t low, high;
    trip_range(plan, widths, &low, &high);
    uint64_t setup = vector_setup(plan, false), step = plan->lanes * copies_of(plan), entry = plan->tail_cost ? tail_entry(plan) : UINT64_MAX;
    uint64_t best = UINT64_MAX;
    for (size_t candidate = 0; candidate < 2 + plan->num_widths; candidate++) {
        lv_remainder_t remainder = candidate == 0 ? LV_REMAINDER_SCALAR : candidate == 1 ? LV_REMAINDER_MASKED : LV_REMAINDER_NARROWER;
        const lv_width *width = candidate >= 2 ? &plan->widths[candidate - 2] : NULL;
        if ((remainder == LV_REMAINDER_MASKED && entry == UINT64_MAX) || (width && (plan->open || width->bytes >= plan->vector->size)))
            continue;
        uint64_t sum = 0;
        for (uint64_t trips = low; trips <= high; trips++)
            sum += setup + trips / step * copies_of(plan) * plan->vector_cost + remainder_cost(plan, remainder, width, entry, trips % step);
        uint64_t total = sum / (high - low + 1);
        if (total < best) {
            best = total;
            if (chosen)
                *chosen = remainder;
            if (bytes)
                *bytes = width ? width->bytes : 0;
        }
    }
    return best;
}

/* The vector width: of those up to the target's preferred one at which
 * every operation runs, the one whose loops cost least (vector_total; the
 * narrower on a tie), priced into `plan`.  RUN_UNCHANGED when none runs. */
static anvil_pass_result_t choose_width(lv_plan *plan)
{
    size_t best = 0, priced = 0;
    uint64_t best_total = 0;
    plan->num_widths = 0;
    for (size_t bytes = 0; anvil_opt_next_vector_width(plan->ctx, plan->element, &bytes);) {
        /* A remainder loop stays below its vector loop's width. */
        if (plan->header->remainder_bytes && bytes > plan->header->remainder_bytes)
            break;
        anvil_pass_result_t status = vector_costs(plan, bytes);
        if (status == ANVIL_PASS_RUN_ERROR)
            return status;
        priced = status == ANVIL_PASS_RUN_CHANGED ? bytes : 0;
        if (!priced)
            continue;
        uint64_t total = vector_total(plan, true, NULL, NULL);
        if (!best || total < best_total) {
            best = bytes;
            best_total = total;
        }
        if (plan->num_widths < LV_WIDTH_LIMIT)
            plan->widths[plan->num_widths++] = (lv_width){.bytes = bytes, .lanes = plan->lanes, .vector_cost = plan->vector_cost, .setup = vector_setup(plan, true)};
    }
    if (!best)
        return ANVIL_PASS_RUN_UNCHANGED;
    return best == priced ? ANVIL_PASS_RUN_CHANGED : vector_costs(plan, best);
}

/* Whether the vector loop, its setup and its remainder cost less than the
 * scalar loop alone over the trip counts of trip_range (a loop that is not
 * a remainder runs one vector at least). */
static bool profitable(const lv_plan *plan)
{
    uint64_t low, high;
    trip_range(plan, false, &low, &high);
    return (plan->header->remainder_trips || low >= plan->lanes) && vector_total(plan, false, NULL, NULL) < (low + high) / 2 * plan->scalar_cost;
}

/* How many copies of the vector body one vector iteration runs: more than
 * one when the body is one small block (the loop's own work per element
 * halves, and accumulators chaining the iterations get one per copy,
 * combined after the loop) and the copies' values fit the target's
 * registers. */
static bool reduction_from_identity(const lv_reduction *reduction);

static size_t interleave(const lv_plan *plan)
{
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(plan->ctx);
    uint64_t trips;
    if (!arch || plan->chain_count != 1 || plan->count > LV_INTERLEAVE_BODY || plan->header->remainder_trips)
        return 1;
    if (constant_trips(plan, &trips) && trips < plan->lanes * LV_INTERLEAVE * 2)
        return 1;
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        if (!reduction_from_identity(&plan->reductions[reduction]))
            return 1;  /* min/max: the copies would need a lane-wise combine */
    }
    /* Without accumulators the gain is the loop's own work, against a
     * second set of addresses: only with general registers to spare, or
     * where the copies' accesses are the first's plus a displacement (a
     * scaled index the target folds: same registers). */
    bool same_registers = anvil_opt_index_scale_folds(arch, plan->element->size) || arch->index_scale_access;
    if (!plan->num_reductions && anvil_ctx_register_count(plan->ctx, ANVIL_REGISTERS_GENERAL) < LV_INTERLEAVE_GPRS && !same_registers)
        return 1;
    size_t registers = LV_INTERLEAVE * (plan->num_reductions + LV_INTERLEAVE_TEMPS);
    return registers <= anvil_ctx_register_count(plan->ctx, ANVIL_REGISTERS_VECTOR) ? LV_INTERLEAVE : 1;
}

/* ------------------------------------------------------------------------
 * Construction.  Everything is created detached first; nothing live changes
 * until every allocation has succeeded.
 * ------------------------------------------------------------------------ */

typedef struct {
    anvil_instr_t *items[LV_BODY_LIMIT * 4 + 64];
    size_t count;
} lv_list;

static anvil_instr_t *make(lv_plan *plan, lv_list *list, anvil_op_t op, anvil_type_t *type, anvil_value_t *const *operands, size_t count)
{
    if (list->count == sizeof(list->items) / sizeof(list->items[0]))
        return NULL;
    anvil_instr_t *instr = anvil_instr_create(plan->ctx, op, type ? type : plan->ctx->type_void, type ? "vec" : NULL);
    if (!instr || (count && !anvil_instr_add_operands(instr, operands, count)))
        return NULL;
    if (plan->origin)
        instr->loc = plan->origin->loc;
    list->items[list->count++] = instr;
    return instr;
}

static anvil_value_t *index_const(lv_plan *plan, int64_t value)
{
    return anvil_opt_make_const_int(plan->ctx, plan->phi->result->type, value);
}

static anvil_instr_t *make_phi(lv_plan *plan, anvil_type_t *type)
{
    return anvil_opt_make_phi(plan->ctx, type, 2, "vec.index");
}

/* A stream's address at loop index `at` (the start: the first
 * iteration's; the limit: just past the last iteration's), as an integer. */
static anvil_value_t *stream_address(lv_plan *plan, lv_list *list, const anvil_instr_t *gep, anvil_value_t *at, anvil_type_t *address_type)
{
    anvil_value_t *operands[LV_GEP_OPERANDS];
    size_t last = gep->num_operands - 1;
    for (size_t operand = 0; operand < last; operand++)
        operands[operand] = gep->operands[operand];
    operands[last] = at;
    anvil_value_t *index = gep->operands[last];
    if (index != plan->phi->result) {
        /* An extended loop index: extend `at` the same way. */
        const anvil_instr_t *extend = index->data.instr;
        anvil_instr_t *start = make(plan, list, extend->op, index->type, &at, 1);
        if (!start)
            return NULL;
        operands[last] = start->result;
    }
    anvil_instr_t *address = make(plan, list, ANVIL_OP_GEP, gep->result->type, operands, gep->num_operands);
    if (!address || !anvil_instr_copy_attributes(address, gep))
        return NULL;
    anvil_instr_t *integer = make(plan, list, ANVIL_OP_PTRTOINT, address_type, &address->result, 1);
    return integer ? integer->result : NULL;
}

/* `safe` and `condition` (just `condition` when `safe` is NULL). */
static anvil_value_t *all_of(lv_plan *plan, lv_list *list, anvil_value_t *safe, anvil_value_t *condition)
{
    if (!safe)
        return condition;
    anvil_value_t *operands[] = {safe, condition};
    anvil_instr_t *both = make(plan, list, ANVIL_OP_AND, plan->ctx->type_i1, operands, 2);
    return both ? both->result : NULL;
}

/* Whether streams a and b of elements of different sizes (mixed widths)
 * never meet: both run forward from their first addresses and one's whole
 * range ends before the other's begins.  Their distance changes every
 * iteration, so a distance at the start says nothing. */
static anvil_value_t *ranges_apart(lv_plan *plan, lv_list *list, size_t a, size_t b, anvil_value_t *const *firsts, anvil_type_t *address_type)
{
    anvil_type_t *unsigned_address = address_type->size == 8 ? anvil_type_u64(plan->ctx) : anvil_type_u32(plan->ctx);
    anvil_value_t *first[2], *end[2];
    for (size_t side = 0; side < 2; side++) {
        size_t stream = side ? b : a;
        anvil_value_t *limit = stream_address(plan, list, plan->streams[stream], plan->limit, address_type);
        anvil_instr_t *low = make(plan, list, ANVIL_OP_BITCAST, unsigned_address, (anvil_value_t **)&firsts[stream], 1);
        anvil_instr_t *high = limit ? make(plan, list, ANVIL_OP_BITCAST, unsigned_address, &limit, 1) : NULL;
        if (!low || !high)
            return NULL;
        first[side] = low->result;
        end[side] = high->result;
    }
    anvil_value_t *forward_a[] = {first[0], end[0]}, *forward_b[] = {first[1], end[1]};
    anvil_value_t *a_first[] = {end[0], first[1]}, *b_first[] = {end[1], first[0]};
    anvil_instr_t *checks[] = {make(plan, list, ANVIL_OP_CMP_ULE, plan->ctx->type_i1, forward_a, 2),
                               make(plan, list, ANVIL_OP_CMP_ULE, plan->ctx->type_i1, forward_b, 2),
                               make(plan, list, ANVIL_OP_CMP_ULE, plan->ctx->type_i1, a_first, 2),
                               make(plan, list, ANVIL_OP_CMP_ULE, plan->ctx->type_i1, b_first, 2)};
    if (!checks[0] || !checks[1] || !checks[2] || !checks[3])
        return NULL;
    anvil_value_t *either_ops[] = {checks[2]->result, checks[3]->result};
    anvil_instr_t *either = make(plan, list, ANVIL_OP_OR, plan->ctx->type_i1, either_ops, 2);
    anvil_value_t *forward = all_of(plan, list, checks[0]->result, checks[1]->result);
    return either && forward ? all_of(plan, list, forward, either->result) : NULL;
}

/* The end of the vector iterations, computed in the preheader:
 * n - ((n - start) mod lanes), and in *checks_out (NULL: none) the
 * conditions they run under besides start != end: no two bases stored
 * through overlapping within one vector, the early exits' vectors aligned,
 * with them a nonempty trip.  A nonempty trip as the only condition
 * selects start for the end instead: the guard then branches on start !=
 * end alone, where the joined form builds two truth values and their AND.
 * An epilogue takes the vector loop's overlap and alignment verdict
 * (remainder_checked) for its own: a narrower vector reaches less far, and
 * the vector loop's end keeps its streams aligned. */
static anvil_value_t *vector_end(lv_plan *plan, lv_list *list, anvil_value_t **checks_out)
{
    anvil_ctx_t *ctx = plan->ctx;
    anvil_type_t *index_type = plan->phi->result->type;
    anvil_value_t *span_ops[] = {plan->limit, plan->start};
    anvil_instr_t *span = make(plan, list, ANVIL_OP_SUB, index_type, span_ops, 2);
    anvil_value_t *rest_ops[] = {span ? span->result : NULL, index_const(plan, (int64_t)(plan->lanes * copies_of(plan)) - 1)};
    anvil_instr_t *rest = span ? make(plan, list, ANVIL_OP_AND, index_type, rest_ops, 2) : NULL;
    anvil_value_t *end_ops[] = {plan->limit, rest ? rest->result : NULL};
    anvil_instr_t *end = rest ? make(plan, list, ANVIL_OP_SUB, index_type, end_ops, 2) : NULL;
    if (!end)
        return NULL;

    anvil_value_t *safe = NULL;
    if (plan->bounded) {
        bool is_unsigned = anvil_op_is_unsigned_compare(plan->compare->op);
        anvil_value_t *ops[] = {plan->start, plan->limit};
        anvil_instr_t *nonempty = make(plan, list, is_unsigned ? ANVIL_OP_CMP_ULT : ANVIL_OP_CMP_LT, ctx->type_i1, ops, 2);
        if (!nonempty)
            return NULL;
        safe = nonempty->result;
    }
    anvil_value_t *inherited = plan->header->remainder_checked;
    if (inherited && !(safe = all_of(plan, list, safe, inherited)))
        return NULL;
    bool checked = inherited != NULL;

    anvil_type_t *address_type = anvil_address_integer(ctx, true);
    /* The body copies' operations interleave (build_body): a later copy
     * reads before an earlier one stores, so the streams must be apart by
     * every copy's lanes (mixed widths: those of the widest stream; streams
     * of different element sizes, ranges_apart). */
    int64_t reach = (int64_t)(plan->lanes * (plan->mixed ? plan->widest : plan->element)->size * copies_of(plan));
    anvil_value_t *addresses[LV_STREAM_LIMIT] = {0};
    for (size_t a = 0; !inherited && a < plan->num_streams; a++) {
        for (size_t b = a + 1; b < plan->num_streams; b++) {
            if (!needs_overlap_check(plan, a, b))
                continue;
            for (size_t side = 0; side < 2; side++) {
                size_t stream = side ? b : a;
                if (!addresses[stream] && !(addresses[stream] = stream_address(plan, list, plan->streams[stream], plan->start, address_type)))
                    return NULL;
            }
            if (plan->streams[a]->result->type->data.pointee->size != plan->streams[b]->result->type->data.pointee->size) {
                anvil_value_t *apart = ranges_apart(plan, list, a, b, addresses, address_type);
                if (!apart || !(safe = all_of(plan, list, safe, apart)))
                    return NULL;
                checked = true;
                continue;
            }
            /* |d| >= reach as one unsigned compare: d + reach - 1 u>= 2 * reach - 1. */
            anvil_type_t *unsigned_address = anvil_address_integer(ctx, false);
            anvil_value_t *bias = anvil_opt_make_const_int(ctx, unsigned_address, reach - 1);
            anvil_value_t *span = anvil_opt_make_const_int(ctx, unsigned_address, 2 * reach - 1);
            anvil_value_t *zero = anvil_opt_make_const_int(ctx, address_type, 0);
            anvil_value_t *distance_ops[] = {addresses[b], addresses[a]};
            anvil_instr_t *distance = make(plan, list, ANVIL_OP_SUB, address_type, distance_ops, 2);
            anvil_instr_t *bits = distance ? make(plan, list, ANVIL_OP_BITCAST, unsigned_address, &distance->result, 1) : NULL;
            if (!bits || !bias || !span)
                return NULL;
            anvil_value_t *shifted_ops[] = {bits->result, bias};
            anvil_instr_t *shifted = make(plan, list, ANVIL_OP_ADD, unsigned_address, shifted_ops, 2);
            anvil_value_t *same_ops[] = {distance->result, zero}, *apart_ops[] = {shifted ? shifted->result : NULL, span};
            anvil_instr_t *same = make(plan, list, ANVIL_OP_CMP_EQ, ctx->type_i1, same_ops, 2);
            anvil_instr_t *apart = shifted ? make(plan, list, ANVIL_OP_CMP_UGE, ctx->type_i1, apart_ops, 2) : NULL;
            if (!same || !apart)
                return NULL;
            anvil_value_t *ok_ops[] = {same->result, apart->result};
            anvil_instr_t *ok = make(plan, list, ANVIL_OP_OR, ctx->type_i1, ok_ops, 2);
            if (!ok || !(safe = all_of(plan, list, safe, ok->result)))
                return NULL;
            checked = true;
        }
    }

    /* Early exits read lanes past the one that leaves: only aligned
     * vectors, which stay within a protection block holding a byte the
     * scalar loop reads (see vector_costs). */
    for (size_t stream = 0; !inherited && plan->chain_count > 1 && stream < plan->num_streams; stream++) {
        if (!addresses[stream] && !(addresses[stream] = stream_address(plan, list, plan->streams[stream], plan->start, address_type)))
            return NULL;
        anvil_value_t *low_ops[] = {addresses[stream], anvil_opt_make_const_int(ctx, address_type, (int64_t)plan->vector->size - 1)};
        anvil_instr_t *low = make(plan, list, ANVIL_OP_AND, address_type, low_ops, 2);
        anvil_value_t *aligned_ops[] = {low ? low->result : NULL, anvil_opt_make_const_int(ctx, address_type, 0)};
        anvil_instr_t *aligned = low ? make(plan, list, ANVIL_OP_CMP_EQ, ctx->type_i1, aligned_ops, 2) : NULL;
        if (!aligned || !(safe = all_of(plan, list, safe, aligned->result)))
            return NULL;
        checked = true;
    }
    *checks_out = checked ? safe : NULL;
    if (!safe || checked)
        return end->result;
    anvil_value_t *select_ops[] = {safe, end->result, plan->start};
    anvil_instr_t *select = make(plan, list, ANVIL_OP_SELECT, index_type, select_ops, 3);
    return select ? select->result : NULL;
}

typedef struct lv_map_s {
    const anvil_value_t *scalar[LV_BODY_LIMIT * 2];
    anvil_value_t *vector[LV_BODY_LIMIT * 2];
    size_t count;
} lv_map;

static anvil_value_t *map_get(const lv_map *map, const anvil_value_t *scalar)
{
    for (size_t index = 0; index < map->count; index++) {
        if (map->scalar[index] == scalar)
            return map->vector[index];
    }
    return NULL;
}

static bool map_put(lv_map *map, const anvil_value_t *scalar, anvil_value_t *vector)
{
    if (map->count == sizeof(map->scalar) / sizeof(map->scalar[0]))
        return false;
    map->scalar[map->count] = scalar;
    map->vector[map->count++] = vector;
    return true;
}

/* The vector form of a lane operand; invariants are splat once in the
 * preheader. */
static anvil_value_t *lane_value(lv_plan *plan, lv_map *map, lv_list *preheader, const anvil_value_t *scalar)
{
    anvil_value_t *mapped = map_get(map, scalar);
    if (mapped || in_loop(plan, scalar))
        return mapped;
    if (plan->invariants && (mapped = map_get(plan->invariants, scalar)))
        return map_put(map, scalar, mapped) ? mapped : NULL;
    anvil_value_t *operand = (anvil_value_t *)scalar;
    anvil_type_t *vector = plan->mixed ? part_vector(plan, scalar->type) : plan->vector;
    anvil_instr_t *splat = vector ? make(plan, preheader, ANVIL_OP_SPLAT, vector, &operand, 1) : NULL;
    if (!splat || !map_put(map, scalar, splat->result) || (plan->invariants && !map_put(plan->invariants, scalar, splat->result)))
        return NULL;
    return splat->result;
}

/* The lane form of an operand of a widened operation: widened lane data
 * is already in the lanes; an invariant is truncated to the lane type
 * (constants at compile time) and broadcast. */
static anvil_value_t *narrow_value(lv_plan *plan, lv_map *map, lv_list *preheader, anvil_value_t *wide)
{
    anvil_value_t *mapped = map_get(map, wide);
    if (mapped || in_loop(plan, wide))
        return mapped;
    if (plan->invariants && (mapped = map_get(plan->invariants, wide)))
        return map_put(map, wide, mapped) ? mapped : NULL;
    anvil_value_t *narrow;
    if (wide->kind == ANVIL_VAL_CONST_INT) {
        narrow = anvil_opt_make_const_int(plan->ctx, plan->element, wide->data.i);
    } else {
        anvil_instr_t *truncate = make(plan, preheader, ANVIL_OP_TRUNC, plan->element, &wide, 1);
        narrow = truncate ? truncate->result : NULL;
    }
    anvil_value_t *lanes = narrow ? lane_value(plan, map, preheader, narrow) : NULL;
    if (!lanes || !map_put(map, wide, lanes) || (plan->invariants && !map_put(plan->invariants, wide, lanes)))
        return NULL;
    return lanes;
}

/* The halves of `value` widened by `cast` into lanes of `vector`, in
 * halves[0] (low) and halves[1] (high); false on allocation failure. */
static bool build_widen(lv_plan *plan, lv_list *body, anvil_op_t cast, anvil_type_t *vector, anvil_value_t **value, anvil_value_t **halves)
{
    for (size_t high = 0; high < 2; high++) {
        anvil_instr_t *made = make(plan, body, high ? ANVIL_OP_WIDEN_HIGH : ANVIL_OP_WIDEN_LOW, vector, value, 1);
        if (!made)
            return false;
        made->lane_cast = cast;
        halves[high] = made->result;
    }
    return true;
}

/* acc + the products of the lanes of operands[1] and operands[2] (DOT
 * order) from operands[0]: one DOT, or with `halved` each factor widened
 * into two halves by its extension and a DOT of each pair of halves. */
static anvil_instr_t *build_dot(lv_plan *plan, lv_list *body, const lv_reduction *reduction, anvil_value_t **operands)
{
    if (reduction->halved == ANVIL_OP_NOP)
        return make(plan, body, reduction->accumulate, reduction->vector, operands, 3);
    anvil_type_t *half = doubled_lanes(plan);
    if (!half)
        return NULL;
    const anvil_instr_t *product = added_product(plan, reduction->update->operands[reduction->lane_side]);
    anvil_value_t *halves[2][2] = {{NULL, NULL}, {NULL, NULL}};
    for (size_t factor = 0; factor < 2; factor++) {
        if (factor && square_of_lane(product)) {
            halves[1][0] = halves[0][0];
            halves[1][1] = halves[0][1];
            break;
        }
        bool zero = reduction->accumulate == ANVIL_OP_DOT_ZEXT || (reduction->accumulate == ANVIL_OP_DOT_ZEXT_SEXT && factor == 0);
        if (!build_widen(plan, body, zero ? ANVIL_OP_ZEXT : ANVIL_OP_SEXT, half, &operands[1 + factor], halves[factor]))
            return NULL;
    }
    anvil_value_t *sum = operands[0];
    anvil_instr_t *made = NULL;
    for (size_t high = 0; high < 2; high++) {
        anvil_value_t *step[] = {sum, halves[0][high], halves[1][high]};
        if (!(made = make(plan, body, reduction->halved, reduction->vector, step, 3)))
            return NULL;
        sum = made->result;
    }
    return made;
}

/* The lane operands of comparison instrs[position]. */
static bool mask_operands(lv_plan *plan, lv_map *map, lv_list *preheader, size_t position, anvil_value_t **operands)
{
    const anvil_instr_t *instr = plan->instrs[position];
    for (size_t operand = 0; operand < 2; operand++)
        operands[operand] = plan->narrowed[position] ? narrow_value(plan, map, preheader, instr->operands[operand])
                                                     : lane_value(plan, map, preheader, instr->operands[operand]);
    return operands[0] && operands[1];
}

/* The vector body: chain[j]'s work in bodies[j], and for each early exit
 * hits[j], true when any lane leaves (the scalar loop then finds which).
 * Invariants are broadcast once in `preheader`: the caller's map
 * (plan->invariants) holds them for every body it builds.  With
 * plan->control set (a masked iteration) the loads and stores are masked
 * by it. */
static bool build_body(lv_plan *plan, lv_list *bodies, lv_list *preheader, size_t copies, anvil_value_t *const *indexes, anvil_value_t **hits,
                       anvil_value_t *const (*accumulators)[LV_REDUCTION_LIMIT], anvil_value_t *(*updated)[LV_REDUCTION_LIMIT])
{
    lv_map maps[LV_INTERLEAVE];
    anvil_type_t *vector_pointer = anvil_type_ptr(plan->ctx, plan->vector);
    if (!vector_pointer || !plan->invariants || copies == 0 || copies > LV_INTERLEAVE)
        return false;
    for (size_t copy = 0; copy < copies; copy++) {
        maps[copy].count = 0;
        if (!map_put(&maps[copy], plan->phi->result, indexes[copy]))
            return false;
        for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
            if (!map_put(&maps[copy], plan->reductions[reduction].phi->result, accumulators[copy][reduction]))
                return false;
        }
    }
    plan->origin = NULL;
    bool built = true;

    /* Each operation of every copy before the next operation: the copies'
     * accesses of one stream sit together (pairs for the printers). The run
     * time overlap test spans every copy's lanes (vector_end). */
    for (size_t at = 0; built && at < plan->count * copies; at++) {
        size_t position = at / copies, copy = at % copies;
        lv_map *map = &maps[copy];
        anvil_instr_t *instr = plan->instrs[position];
        plan->origin = instr;
        lv_list *body = &bodies[plan->block_of[position]];
        anvil_value_t *operands[LV_GEP_OPERANDS] = {0};
        anvil_instr_t *made = NULL;
        switch (plan->classes[position]) {
        case LV_SKIP:
        case LV_BOUND:
        case LV_DOT:
        case LV_CONVERT:
            continue;
        case LV_INDEX:
        case LV_ADDRESS: {
            /* A later copy's access is the first copy's, `copy` vectors on,
             * where the target folds that displacement with the index or
             * into a vector access through a stream (one with writeback);
             * elsewhere base[i + k] (a base hoisted per copy for targets
             * whose vector accesses take two registers). */
            const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(plan->ctx);
            bool displaced = arch && (anvil_ctx_indexed_displacement(plan->ctx, (int64_t)(copy * plan->vector->size), plan->vector->size) ||
                                      arch->address_increment_bytes >= plan->vector->size);
            if (copy > 0 && displaced && plan->classes[position] == LV_ADDRESS && map_get(&maps[0], instr->result)) {
                anvil_value_t *ahead[] = {map_get(&maps[0], instr->result), index_const(plan, (int64_t)copy)};
                made = make(plan, body, ANVIL_OP_GEP, vector_pointer, ahead, 2);
                if (made)
                    made->aux_type = plan->vector;
                break;
            }
            /* The same scalar computation on the vector index. */
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                anvil_value_t *mapped = map_get(map, instr->operands[operand]);
                operands[operand] = mapped ? mapped : instr->operands[operand];
            }
            made = make(plan, body, instr->op, instr->result->type, operands, instr->num_operands);
            if (!made || !anvil_instr_copy_attributes(made, instr))
                return false;
            if (plan->classes[position] == LV_ADDRESS) {
                anvil_value_t *address = made->result;
                made = make(plan, body, ANVIL_OP_BITCAST, vector_pointer, &address, 1);
            }
            break;
        }
        case LV_WIDE:
        case LV_VECTOR:
            if (lane_identity(plan, position)) {
                anvil_value_t *same = map_get(map, instr->operands[0]);
                if (!same || !map_put(map, instr->result, same))
                    return false;
                continue;
            }
            if (plan->saturating[position]) {
                /* The clamped sum's lanes, saturated. */
                const anvil_instr_t *sum = plan->instrs[plan->clamp_source[position]];
                operands[0] = map_get(map, sum->operands[0]);
                operands[1] = map_get(map, sum->operands[1]);
                made = operands[0] && operands[1] ? make(plan, body, plan->lane_op[position], plan->vector, operands, 2) : NULL;
                break;
            }
            if (plan->classes[position] == LV_WIDE && instr->op == ANVIL_OP_SELECT) {
                operands[0] = map_get(map, instr->operands[0]);
                operands[1] = narrow_value(plan, map, preheader, instr->operands[1]);
                operands[2] = narrow_value(plan, map, preheader, instr->operands[2]);
                made = operands[0] && operands[1] && operands[2] ? make(plan, body, ANVIL_OP_SELECT, plan->vector, operands, 3) : NULL;
                break;
            }
            if (plan->classes[position] == LV_WIDE) {
                anvil_op_t op = min_max_reduce(instr->op) != ANVIL_OP_NOP ? plan->lane_op[position] : instr->op;
                size_t count = instr->num_operands;
                for (size_t operand = 0; operand < count; operand++)
                    operands[operand] = narrow_value(plan, map, preheader, instr->operands[operand]);
                made = operands[0] && (count < 2 || operands[1]) ? make(plan, body, op, plan->vector, operands, count) : NULL;
                break;
            }
            if (instr->op == ANVIL_OP_LOAD) {
                operands[0] = map_get(map, instr->operands[0]);
                operands[1] = plan->control;
                made = operands[0] ? make(plan, body, plan->control ? ANVIL_OP_MASKED_LOAD : ANVIL_OP_LOAD, plan->vector, operands, plan->control ? 2 : 1)
                                   : NULL;
                break;
            }
            if (instr->op == ANVIL_OP_SELECT) {
                operands[0] = map_get(map, instr->operands[0]);
                operands[1] = lane_value(plan, map, preheader, instr->operands[1]);
                operands[2] = lane_value(plan, map, preheader, instr->operands[2]);
                /* A mask is all ones where it holds: choosing 1 or 0 is
                 * the mask and 1, choosing -1 or 0 the mask itself. */
                bool ones = selects_one(instr->result), all = anvil_opt_is_int_constant(instr->operands[1], -1);
                if (operands[0] && operands[1] && (ones || (all && anvil_opt_is_int_constant(instr->operands[2], 0))) && anvil_type_is_integer(plan->element)) {
                    anvil_instr_t *lanes = operands[0]->kind == ANVIL_VAL_INSTR ? operands[0]->data.instr : NULL;
                    if (lanes && !anvil_types_equal(operands[0]->type, plan->vector))
                        lanes = make(plan, body, ANVIL_OP_BITCAST, plan->vector, operands, 1);
                    anvil_value_t *masked[] = {lanes ? lanes->result : NULL, operands[1]};
                    made = lanes && ones ? make(plan, body, ANVIL_OP_AND, plan->vector, masked, 2) : lanes;
                    break;
                }
                made = operands[0] && operands[1] && operands[2] ? make(plan, body, ANVIL_OP_SELECT, plan->vector, operands, 3) : NULL;
                break;
            }
            if (instr->num_operands != 2) {
                bool mapped = true;
                for (size_t operand = 0; operand < instr->num_operands; operand++)
                    mapped = (operands[operand] = lane_value(plan, map, preheader, instr->operands[operand])) && mapped;
                made = mapped ? make(plan, body, instr->op, plan->vector, operands, instr->num_operands) : NULL;
                break;
            }
            operands[0] = lane_value(plan, map, preheader, instr->operands[0]);
            /* A uniform shift keeps its scalar count. */
            operands[1] = plan->uniform[position] ? instr->operands[1] : lane_value(plan, map, preheader, instr->operands[1]);
            /* x + (mask & 1) is x - mask (a mask lane is 0 or -1). */
            for (size_t side = 0; instr->op == ANVIL_OP_ADD && side < 2 && operands[0] && operands[1]; side++) {
                anvil_value_t *bit = operands[side];
                if (selects_one(instr->operands[side]) && bit->kind == ANVIL_VAL_INSTR && bit->data.instr->op == ANVIL_OP_AND) {
                    anvil_value_t *difference[] = {operands[1 - side], bit->data.instr->operands[0]};
                    made = make(plan, body, ANVIL_OP_SUB, plan->vector, difference, 2);
                    break;
                }
            }
            if (!made)
                made = operands[0] && operands[1] ? make(plan, body, instr->op, plan->vector, operands, 2) : NULL;
            break;
        case LV_ACCUM: {
            const lv_reduction *reduction = reduction_of(plan, instr);
            operands[0] = map_get(map, instr->operands[1 - reduction->lane_side]);
            bool dot = anvil_op_is_dot(reduction->accumulate);
            const anvil_instr_t *product = dot ? added_product(plan, instr->operands[reduction->lane_side]) : NULL;
            operands[1] = map_get(map, dot ? product->operands[reduction->swapped ? 1 : 0] : instr->operands[reduction->lane_side]);
            operands[2] = dot ? map_get(map, product->operands[reduction->swapped ? 0 : 1]) : NULL;
            if (plan->lane_mask && operands[1]) {
                /* Lanes past a masked iteration's count add zero (a dot
                 * product's: one factor zero). */
                anvil_value_t *kept_ops[] = {plan->lane_mask, operands[1], plan->zero};
                anvil_instr_t *kept = make(plan, body, ANVIL_OP_SELECT, plan->vector, kept_ops, 3);
                operands[1] = kept ? kept->result : NULL;
            }
            if (!dot)
                made = operands[0] && operands[1] ? make(plan, body, reduction->accumulate, reduction->vector, operands, 2) : NULL;
            else
                made = operands[0] && operands[1] && operands[2] ? build_dot(plan, body, reduction, operands) : NULL;
            break;
        }
        case LV_MASK: {
            anvil_type_t *mask = anvil_type_vector_mask(plan->ctx, plan->vector);
            made = mask && mask_operands(plan, map, preheader, position, operands) ? make(plan, body, plan->lane_op[position], mask, operands, 2)
                                                                                     : NULL;
            if (made)
                made->fcmp_pred = instr->fcmp_pred;
            break;
        }
        case LV_STORE:
            operands[0] = lane_value(plan, map, preheader, instr->operands[0]);
            operands[1] = map_get(map, instr->operands[1]);
            operands[2] = plan->control;
            made = operands[0] && operands[1] ? make(plan, body, plan->control ? ANVIL_OP_MASKED_STORE : ANVIL_OP_STORE, NULL, operands, plan->control ? 3 : 2)
                                              : NULL;
            break;
        }
        if (!made || (made->result && !map_put(map, instr->result, made->result)))
            built = false;
    }
    plan->origin = NULL;
    if (!built)
        return false;

    for (size_t copy = 0; copy < copies; copy++) {
        for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
            if (!(updated[copy][reduction] = map_get(&maps[copy], plan->reductions[reduction].update->result)))
                return false;
        }
    }
    /* Early exits: one copy only (see interleave). */
    lv_map *map = &maps[0];

    anvil_type_t *mask = plan->chain_count > 1 ? anvil_type_vector_mask(plan->ctx, plan->vector) : NULL;
    if (plan->chain_count > 1 && !mask)
        return false;
    for (size_t block = 0; block + 1 < plan->chain_count; block++) {
        lv_list *body = &bodies[block];
        /* The any-lane test stands for the scalar exit branch. */
        plan->origin = plan->chain[block]->last;
        size_t position = body_index(plan, plan->chain[block]->last->operands[0]);
        anvil_instr_t *compare = plan->instrs[position];
        anvil_value_t *leaving = map_get(map, compare->result);
        if (!plan->exit_on_true[block]) {
            anvil_op_t op;
            anvil_fcmp_pred_t pred;
            anvil_value_t *operands[2];
            anvil_instr_t *inverse = mask_operands(plan, map, preheader, position, operands) &&
                                             anvil_opt_inverse_compare(plan->lane_op[position], compare->fcmp_pred, &op, &pred)
                                         ? make(plan, body, op, mask, operands, 2)
                                         : NULL;
            if (!inverse)
                return false;
            inverse->fcmp_pred = pred;
            leaving = inverse->result;
        }
        if (leaving && plan->open && block == 0) {
            anvil_value_t *kept_ops[] = {leaving, plan->keep};
            anvil_instr_t *kept = make(plan, body, ANVIL_OP_AND, mask, kept_ops, 2);
            leaving = kept ? kept->result : NULL;
        }
        anvil_instr_t *any = leaving ? make(plan, body, ANVIL_OP_REDUCE_OR, mask->data.vector.element, &leaving, 1) : NULL;
        anvil_value_t *test_ops[] = {any ? any->result : NULL, anvil_opt_make_const_int(plan->ctx, mask->data.vector.element, 0)};
        anvil_instr_t *hit = any && test_ops[1] ? make(plan, body, ANVIL_OP_CMP_NE, plan->ctx->type_i1, test_ops, 2) : NULL;
        if (!hit)
            return false;
        hits[block] = hit->result;
    }
    return true;
}

/* min/max start from the start value (any lane may hold it); the others
 * from the identity of their operation, combining the start value at the
 * end. */
static bool reduction_from_identity(const lv_reduction *reduction)
{
    return reduction->combine != ANVIL_OP_SELECT && min_max_reduce(reduction->combine) == ANVIL_OP_NOP;
}

static anvil_value_t *accumulator_identity(lv_plan *plan, const lv_reduction *reduction)
{
    anvil_type_t *lane = anvil_type_vector_element(accumulator_vector(plan, reduction));
    if (!reduction_from_identity(reduction))
        return reduction->init;
    return anvil_opt_identity(plan->ctx, reduction->combine, lane);
}

/* A lane type of mixed widths (lv_plan.mixed: a loop the single-width plan
 * refuses, of one block without accumulators, run with `lanes` of its
 * narrowest type per vector iteration): an integer of 8 to 64 bits or an
 * FP type. */
static bool mixed_lane_type(const anvil_type_t *type)
{
    if (!type || type->kind == ANVIL_TYPE_I1 || (!anvil_type_is_integer((anvil_type_t *)type) && !anvil_type_is_floating((anvil_type_t *)type)))
        return false;
    return type->size && type->size <= 8 && (type->size & (type->size - 1)) == 0;
}

/* A lane value of `type`: a body value of that lane type, or an
 * invariant of it (broadcast). */
static bool mixed_operand(const lv_plan *plan, const anvil_value_t *value, const anvil_type_t *type)
{
    if (!in_loop(plan, value))
        return anvil_types_equal(value->type, type) && value->kind != ANVIL_VAL_GLOBAL;
    size_t at = body_index(plan, value);
    return at != SIZE_MAX && (plan->classes[at] == LV_VECTOR || plan->classes[at] == LV_CONVERT) &&
           anvil_types_equal(plan->lane_type[at], type);
}

/* The lane address `pointer` names (an LV_ADDRESS of a lane type), or
 * NULL. */
static anvil_instr_t *mixed_address(const lv_plan *plan, const anvil_value_t *pointer, const anvil_type_t *type)
{
    if (operand_class(plan, pointer) != LV_ADDRESS)
        return NULL;
    anvil_instr_t *gep = pointer->data.instr;
    return anvil_types_equal(gep->result->type->data.pointee, type) ? gep : NULL;
}

static bool mixed_lane_operation(const anvil_instr_t *instr)
{
    switch (instr->op) {
    case ANVIL_OP_NEG:
    case ANVIL_OP_NOT:
    case ANVIL_OP_FNEG:
    case ANVIL_OP_FABS:
    case ANVIL_OP_FSQRT:
    case ANVIL_OP_FMA:
        return true;
    default:
        return lane_arithmetic(instr->op) || anvil_op_is_shift(instr->op);
    }
}

/* Classifies chain[0] for mixed widths; `element` becomes the narrowest
 * lane type and `widest` the widest. */
static bool classify_mixed(lv_plan *plan)
{
    const anvil_block_t *current = plan->chain[0];
    for (anvil_instr_t *instr = current->first; instr && instr != current->last; instr = instr->next) {
        if (plan->count == LV_BODY_LIMIT)
            return false;
        size_t index = plan->count++;
        plan->instrs[index] = instr;
        plan->block_of[index] = 0;
        anvil_type_t *type = instr->result ? instr->result->type : NULL;
        lv_class_t class = LV_VECTOR;
        bool cast = instr->num_operands == 1 && instr->op >= ANVIL_OP_TRUNC && instr->op <= ANVIL_OP_UITOFP;
        if (instr->op == ANVIL_OP_NOP || instr == plan->increment) {
            class = LV_SKIP;
        } else if ((instr->op == ANVIL_OP_SEXT || instr->op == ANVIL_OP_ZEXT) && instr->operands[0] == plan->phi->result) {
            class = LV_INDEX;
        } else if (instr->op == ANVIL_OP_GEP) {
            if (instr->num_operands < 2 || instr->num_operands > LV_GEP_OPERANDS ||
                operand_class(plan, instr->operands[instr->num_operands - 1]) != LV_INDEX || !note_stream(plan, instr, false))
                return false;
            for (size_t operand = 0; operand + 1 < instr->num_operands; operand++) {
                if (in_loop(plan, instr->operands[operand]))
                    return false;
            }
            class = LV_ADDRESS;
            type = type->data.pointee;
        } else if (instr->op == ANVIL_OP_LOAD) {
            if (instr->memory_access.is_volatile || !mixed_address(plan, instr->operands[0], type))
                return false;
        } else if (instr->op == ANVIL_OP_STORE) {
            type = instr->operands[0]->type;
            anvil_instr_t *gep = mixed_address(plan, instr->operands[1], type);
            if (instr->memory_access.is_volatile || !gep || !mixed_operand(plan, instr->operands[0], type) || !note_stream(plan, gep, true))
                return false;
            class = LV_STORE;
        } else if (anvil_op_is_any_compare(instr->op)) {
            type = instr->operands[0]->type;
            if (compare_stays_scalar(instr) || !mixed_operand(plan, instr->operands[0], type) || !mixed_operand(plan, instr->operands[1], type))
                return false;
            plan->lane_op[index] = instr->op;
            class = LV_MASK;
        } else if (instr->op == ANVIL_OP_SELECT) {
            size_t at = body_index(plan, instr->operands[0]);
            if (at == SIZE_MAX || plan->classes[at] != LV_MASK || plan->lane_type[at]->size != type->size ||
                !mixed_operand(plan, instr->operands[1], type) || !mixed_operand(plan, instr->operands[2], type))
                return false;
        } else if (cast) {
            /* Lane data only: an invariant source would need a splat of its own type. */
            anvil_type_t *source = instr->operands[0]->type;
            if (!mixed_lane_type(source) || !in_loop(plan, instr->operands[0]) || !mixed_operand(plan, instr->operands[0], source) ||
                (anvil_type_is_floating(source) && !plan->func->fp_vectorization))
                return false;
            class = LV_CONVERT;
        } else if (mixed_lane_operation(instr) && anvil_op_operand_count_valid(instr->op, instr->num_operands)) {
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                const anvil_value_t *value = instr->operands[operand];
                bool count = anvil_op_is_shift(instr->op) && operand == 1 && !in_loop(plan, value);
                if (count ? !anvil_type_is_integer(value->type) : !mixed_operand(plan, value, type))
                    return false;
            }
        } else {
            return false;
        }
        if (class != LV_SKIP && class != LV_INDEX) {
            if (!mixed_lane_type(type))
                return false;
            if (anvil_type_is_floating(type) && !plan->func->fp_vectorization)
                return false;
            if (!plan->element || type->size < plan->element->size)
                plan->element = type;
            if (!plan->widest || type->size > plan->widest->size)
                plan->widest = type;
        }
        plan->lane_type[index] = type;
        plan->classes[index] = class;
    }
    return plan->element != NULL;
}

/* Appends to `steps` the integer extensions (`cast`) or truncations of
 * `from` lanes to `size` bytes, each doubling or halving the width. */
static void resize_integers(anvil_ctx_t *ctx, anvil_op_t cast, size_t from, size_t size, bool is_signed, lv_step *steps, size_t *count)
{
    for (size_t width = from; width != size && *count < LV_STEPS;) {
        width = width < size ? width * 2 : width / 2;
        steps[(*count)++] = (lv_step){width > from ? LV_STEP_WIDEN : LV_STEP_NARROW, cast, anvil_type_int_of_width(ctx, (unsigned)width * 8, is_signed)};
    }
}

/* The cost of steps from `from` lanes at the plan's width, 0 when the
 * target lacks one or a part would hold fewer than two lanes (*failed:
 * a vector type could not be made). */
static unsigned steps_cost(const lv_plan *plan, anvil_type_t *from, const lv_step *steps, size_t count, bool *failed)
{
    unsigned total = 0;
    size_t bytes = plan->lanes * plan->element->size;
    for (size_t step = 0; step < count; step++) {
        anvil_type_t *to = steps[step].to;
        if (to->size > bytes / 2)
            return 0;
        anvil_type_t *vector = part_vector(plan, to);
        if (!vector) {
            *failed = true;
            return 0;
        }
        size_t parts = to->size / plan->element->size, from_parts = from->size / plan->element->size;
        unsigned cost;
        switch (steps[step].kind) {
        case LV_STEP_LANES:
            cost = anvil_vector_shape_cost(plan->ctx, steps[step].cast, vector, ANVIL_VECTOR_SHAPE_LANES) * (unsigned)parts;
            break;
        case LV_STEP_WIDEN:
            cost = widen_cost(plan, steps[step].cast, vector) * (unsigned)from_parts;
            break;
        default:
            cost = anvil_vector_shape_cost(plan->ctx, steps[step].cast, vector, ANVIL_VECTOR_SHAPE_NARROW) * (unsigned)parts;
            break;
        }
        if (!cost)
            return 0;
        total += cost;
        from = to;
    }
    return total;
}

/* The cheapest priced conversion of cast instrs[index] into steps (stored
 * in the plan) and its cost; 0 when the target has none or *failed.  A conversion
 * across lane kinds and widths extends or truncates integers on the
 * integer side and converts at one width, or converts while widening or
 * narrowing by one step (an integer never narrows into FP in two roundings). */
static unsigned plan_conversion(lv_plan *plan, size_t index, bool *failed)
{
    const anvil_instr_t *instr = plan->instrs[index];
    anvil_ctx_t *ctx = plan->ctx;
    anvil_op_t cast = instr->op;
    anvil_type_t *from = instr->operands[0]->type, *to = instr->result->type;
    lv_step candidates[2][LV_STEPS];
    size_t counts[2] = {0, 0};
    bool to_int = cast == ANVIL_OP_FPTOSI || cast == ANVIL_OP_FPTOUI;
    bool from_int = cast == ANVIL_OP_SITOFP || cast == ANVIL_OP_UITOFP;
    bool is_signed = cast == ANVIL_OP_FPTOSI || cast == ANVIL_OP_SITOFP;
    if (from->size == to->size) {
        candidates[0][counts[0]++] = (lv_step){LV_STEP_LANES, cast, to};
    } else if (cast == ANVIL_OP_ZEXT || cast == ANVIL_OP_SEXT || cast == ANVIL_OP_TRUNC) {
        resize_integers(ctx, cast, from->size, to->size, to->is_signed, candidates[0], &counts[0]);
        candidates[0][counts[0] - 1].to = to;
    } else if (cast == ANVIL_OP_FPEXT || cast == ANVIL_OP_FPTRUNC) {
        candidates[0][counts[0]++] = (lv_step){cast == ANVIL_OP_FPEXT ? LV_STEP_WIDEN : LV_STEP_NARROW, cast, to};
    } else if (from_int && to->size > from->size) {
        anvil_op_t extend = is_signed ? ANVIL_OP_SEXT : ANVIL_OP_ZEXT;
        resize_integers(ctx, extend, from->size, to->size, is_signed, candidates[0], &counts[0]);
        candidates[0][counts[0]++] = (lv_step){LV_STEP_LANES, cast, to};
        resize_integers(ctx, extend, from->size, to->size / 2, is_signed, candidates[1], &counts[1]);
        candidates[1][counts[1]++] = (lv_step){LV_STEP_WIDEN, cast, to};
    } else if (from_int && from->size == 2 * to->size) {
        candidates[0][counts[0]++] = (lv_step){LV_STEP_NARROW, cast, to};
    } else if (to_int && to->size > from->size) {
        candidates[0][counts[0]++] = (lv_step){LV_STEP_WIDEN, ANVIL_OP_FPEXT, anvil_type_f64(ctx)};
        candidates[0][counts[0]++] = (lv_step){LV_STEP_LANES, cast, anvil_type_int_of_width(ctx, 64, is_signed)};
        resize_integers(ctx, ANVIL_OP_SEXT, 8, to->size, is_signed, candidates[0], &counts[0]);
        candidates[1][counts[1]++] = (lv_step){LV_STEP_WIDEN, cast, anvil_type_int_of_width(ctx, (unsigned)from->size * 16, is_signed)};
        resize_integers(ctx, ANVIL_OP_SEXT, from->size * 2, to->size, is_signed, candidates[1], &counts[1]);
        candidates[0][counts[0] - 1].to = candidates[1][counts[1] - 1].to = to;
    } else if (to_int) {
        candidates[0][counts[0]++] = (lv_step){LV_STEP_LANES, cast, anvil_type_int_of_width(ctx, (unsigned)from->size * 8, is_signed)};
        resize_integers(ctx, ANVIL_OP_TRUNC, from->size, to->size, is_signed, candidates[0], &counts[0]);
        candidates[1][counts[1]++] = (lv_step){LV_STEP_NARROW, cast, anvil_type_int_of_width(ctx, (unsigned)from->size * 4, is_signed)};
        resize_integers(ctx, ANVIL_OP_TRUNC, from->size / 2, to->size, is_signed, candidates[1], &counts[1]);
        candidates[0][counts[0] - 1].to = candidates[1][counts[1] - 1].to = to;
    }
    unsigned best = 0;
    for (size_t candidate = 0; candidate < 2; candidate++) {
        unsigned cost = counts[candidate] ? steps_cost(plan, from, candidates[candidate], counts[candidate], failed) : 0;
        if (cost && (!best || cost < best)) {
            best = cost;
            plan->num_steps[index] = (uint8_t)counts[candidate];
            memcpy(plan->steps[index], candidates[candidate], sizeof(candidates[candidate]));
        }
    }
    return best;
}

/* vector_costs for mixed widths at `bytes` per vector. */
static anvil_pass_result_t mixed_costs(lv_plan *plan, size_t bytes)
{
    size_t size = plan->element->size;
    if (!size || plan->widest->size > bytes / 2 || bytes % size)
        return ANVIL_PASS_RUN_UNCHANGED;
    plan->lanes = bytes / size;
    plan->vector = anvil_type_vector(plan->ctx, plan->element, plan->lanes);
    if (!plan->vector)
        return ANVIL_PASS_RUN_ERROR;
    plan->splat_cost = 0;
    plan->scalar_cost = plan->vector_cost = LV_LOOP_OVERHEAD;
    memset(plan->uniform, 0, sizeof(plan->uniform));
    /* Instructions built, within an lv_list. */
    size_t built = 0;
    for (size_t index = 0; index < plan->count; index++) {
        anvil_instr_t *instr = plan->instrs[index];
        lv_class_t class = plan->classes[index];
        if (class == LV_SKIP || class == LV_INDEX)
            continue;
        plan->scalar_cost += scalar_cost(plan, instr);
        anvil_type_t *vector = part_vector(plan, plan->lane_type[index]);
        if (!vector)
            return ANVIL_PASS_RUN_ERROR;
        unsigned parts = (unsigned)(plan->lane_type[index]->size / size), cost;
        built += parts * (class == LV_CONVERT ? LV_STEPS : 1) + 1;
        if (class == LV_ADDRESS)
            continue;
        if (class == LV_CONVERT) {
            bool failed = false;
            cost = plan_conversion(plan, index, &failed);
            if (failed)
                return ANVIL_PASS_RUN_ERROR;
        } else {
            anvil_op_t lane_op = class == LV_MASK ? plan->lane_op[index] : instr->op;
            bool invariant_count = anvil_op_is_shift(instr->op) && !in_loop(plan, instr->operands[1]);
            cost = (invariant_count ? invariant_shift_cost(plan, index, vector) : anvil_vector_operation_cost(plan->ctx, lane_op, vector)) * parts;
        }
        if (!cost)
            return ANVIL_PASS_RUN_UNCHANGED;
        plan->vector_cost += cost;
        size_t first = instr->op == ANVIL_OP_LOAD || class == LV_CONVERT ? instr->num_operands : instr->op == ANVIL_OP_SELECT ? 1 : 0;
        size_t last = instr->op == ANVIL_OP_STORE || anvil_op_is_shift(instr->op) ? 1 : instr->num_operands;
        for (size_t operand = first; operand < last; operand++) {
            if (in_loop(plan, instr->operands[operand]))
                continue;
            unsigned splat = anvil_vector_operation_cost(plan->ctx, ANVIL_OP_SPLAT, vector);
            if (!splat)
                return ANVIL_PASS_RUN_UNCHANGED;
            plan->splat_cost += splat;
        }
    }
    return built <= LV_BODY_LIMIT * 4 ? ANVIL_PASS_RUN_CHANGED : ANVIL_PASS_RUN_UNCHANGED;
}

/* Mixed widths for a matched loop the single-width plan refused: a fresh
 * classification, priced at each width as choose_width prices one. */
static anvil_pass_result_t choose_mixed(lv_plan *plan)
{
    if (plan->open || plan->chain_count != 1 || plan->num_reductions || plan->header->remainder_trips)
        return ANVIL_PASS_RUN_UNCHANGED;
    /* The scalar loop runs the remainder: no masked tail or epilogue. */
    plan->tail_cost = 0;
    plan->num_widths = 0;
    plan->count = plan->num_streams = 0;
    plan->element = plan->widest = plan->vector = NULL;
    memset(plan->classes, 0, sizeof(plan->classes));
    memset(plan->narrowed, 0, sizeof(plan->narrowed));
    memset(plan->saturating, 0, sizeof(plan->saturating));
    plan->mixed = true;
    if (!classify_mixed(plan) || !plan->num_streams)
        return ANVIL_PASS_RUN_UNCHANGED;
    size_t best = 0;
    uint64_t best_total = 0;
    for (size_t bytes = 0; anvil_opt_next_vector_width(plan->ctx, plan->element, &bytes);) {
        anvil_pass_result_t status = mixed_costs(plan, bytes);
        if (status == ANVIL_PASS_RUN_ERROR)
            return status;
        if (status != ANVIL_PASS_RUN_CHANGED)
            continue;
        uint64_t total = vector_total(plan, true, NULL, NULL);
        if (!best || total < best_total) {
            best = bytes;
            best_total = total;
        }
    }
    return best ? mixed_costs(plan, best) : ANVIL_PASS_RUN_UNCHANGED;
}

/* The parts of lane operand `scalar` of lane type `type` (invariants
 * broadcast once, every part the same). */
static bool mixed_parts(lv_plan *plan, lv_map *maps, lv_list *preheader, const anvil_value_t *scalar, const anvil_type_t *type,
                        anvil_value_t **parts)
{
    size_t count = type->size / plan->element->size;
    for (size_t part = 0; part < count; part++) {
        if (!(parts[part] = in_loop(plan, scalar) ? map_get(&maps[part], scalar) : lane_value(plan, &maps[part], preheader, scalar)))
            return false;
    }
    return true;
}

/* The steps of cast instrs[position] on the parts in `values` (replaced by
 * the result's). */
static bool build_conversion(lv_plan *plan, lv_list *body, size_t position, anvil_value_t **values)
{
    anvil_type_t *from = plan->instrs[position]->operands[0]->type;
    for (size_t step = 0; step < plan->num_steps[position]; step++) {
        const lv_step *s = &plan->steps[position][step];
        anvil_type_t *vector = part_vector(plan, s->to);
        size_t parts = from->size / plan->element->size;
        anvil_value_t *results[LV_PARTS] = {0};
        for (size_t part = 0; vector && part < parts; part++) {
            if (s->kind == LV_STEP_WIDEN) {
                if (!build_widen(plan, body, s->cast, vector, &values[part], &results[2 * part]))
                    return false;
                continue;
            }
            if (s->kind == LV_STEP_NARROW && part % 2)
                continue;
            bool narrow = s->kind == LV_STEP_NARROW;
            anvil_instr_t *made = make(plan, body, narrow ? ANVIL_OP_NARROW : s->cast, vector, &values[part], narrow ? 2 : 1);
            if (!made)
                return false;
            if (narrow)
                made->lane_cast = s->cast;
            results[narrow ? part / 2 : part] = made->result;
        }
        if (!vector)
            return false;
        memcpy(values, results, sizeof(results));
        from = s->to;
    }
    return true;
}

/* The vector body of a mixed-width plan in `body`: part p of every value
 * in maps[p]. */
static bool build_mixed_body(lv_plan *plan, lv_list *body, lv_list *preheader, anvil_value_t *index)
{
    lv_map *maps = calloc(LV_PARTS, sizeof(*maps));
    lv_map invariants = {0};
    bool built = maps && map_put(&maps[0], plan->phi->result, index);
    plan->invariants = &invariants;
    for (size_t position = 0; built && position < plan->count; position++) {
        anvil_instr_t *instr = plan->instrs[position];
        lv_class_t class = plan->classes[position];
        anvil_type_t *type = plan->lane_type[position];
        plan->origin = instr;
        size_t parts = type ? type->size / plan->element->size : 0;
        anvil_type_t *vector = type ? part_vector(plan, type) : NULL;
        anvil_value_t *operands[LV_GEP_OPERANDS] = {0};
        anvil_value_t *values[3][LV_PARTS] = {{0}};
        if (class == LV_SKIP)
            continue;
        if (class == LV_INDEX || class == LV_ADDRESS) {
            /* The scalar computation on the vector index; an address then
             * names the vector of each part. */
            for (size_t operand = 0; operand < instr->num_operands; operand++) {
                anvil_value_t *mapped = map_get(&maps[0], instr->operands[operand]);
                operands[operand] = mapped ? mapped : instr->operands[operand];
            }
            anvil_instr_t *made = make(plan, body, instr->op, instr->result->type, operands, instr->num_operands);
            built = made && anvil_instr_copy_attributes(made, instr);
            anvil_type_t *pointer = built && class == LV_ADDRESS && vector ? anvil_type_ptr(plan->ctx, vector) : NULL;
            if (built && class == LV_ADDRESS)
                made = pointer ? make(plan, body, ANVIL_OP_BITCAST, pointer, &made->result, 1) : NULL;
            built = made && map_put(&maps[0], instr->result, made->result);
            for (size_t part = 1; built && class == LV_ADDRESS && part < parts; part++) {
                anvil_value_t *ahead[] = {made->result, index_const(plan, (int64_t)part)};
                anvil_instr_t *next = make(plan, body, ANVIL_OP_GEP, pointer, ahead, 2);
                if (next)
                    next->aux_type = vector;
                built = next && map_put(&maps[part], instr->result, next->result);
            }
            continue;
        }
        if (!vector) {
            built = false;
            continue;
        }
        if (class == LV_CONVERT) {
            built = mixed_parts(plan, maps, preheader, instr->operands[0], instr->operands[0]->type, values[0]) &&
                    build_conversion(plan, body, position, values[0]);
            for (size_t part = 0; built && part < parts; part++)
                built = map_put(&maps[part], instr->result, values[0][part]);
            continue;
        }
        size_t first = instr->op == ANVIL_OP_SELECT ? 1 : 0;
        for (size_t operand = first; built && operand < instr->num_operands; operand++) {
            const anvil_value_t *value = instr->operands[operand];
            bool address = (instr->op == ANVIL_OP_LOAD && operand == 0) || (instr->op == ANVIL_OP_STORE && operand == 1);
            bool count = anvil_op_is_shift(instr->op) && operand == 1 && plan->uniform[position];
            for (size_t part = 0; (address || count) && part < parts; part++)
                values[operand][part] = count ? (anvil_value_t *)value : map_get(&maps[part], value);
            if (!address && !count)
                built = mixed_parts(plan, maps, preheader, value, type, values[operand]);
        }
        if (instr->op == ANVIL_OP_SELECT) {
            for (size_t part = 0; built && part < parts; part++)
                built = (values[0][part] = map_get(&maps[part], instr->operands[0])) != NULL;
        }
        anvil_type_t *result = class == LV_MASK ? anvil_type_vector_mask(plan->ctx, vector) : class == LV_STORE ? NULL : vector;
        for (size_t part = 0; built && part < parts; part++) {
            anvil_value_t *part_operands[3];
            for (size_t operand = 0; operand < instr->num_operands && operand < 3; operand++)
                part_operands[operand] = values[operand][part];
            anvil_op_t op = class == LV_MASK ? plan->lane_op[position] : instr->op;
            anvil_instr_t *made = (class == LV_MASK && !result) ? NULL : make(plan, body, op, result, part_operands, instr->num_operands);
            if (made && class == LV_MASK)
                made->fcmp_pred = instr->fcmp_pred;
            built = made && (!made->result || map_put(&maps[part], instr->result, made->result));
        }
    }
    plan->invariants = NULL;
    free(maps);
    return built;
}

/* `value`, an unsigned count, in the integer type `type`. */
static anvil_value_t *convert_count(lv_plan *plan, lv_list *list, anvil_value_t *value, anvil_type_t *type)
{
    if (anvil_types_equal(value->type, type))
        return value;
    anvil_op_t op = anvil_opt_resize_op(anvil_type_bit_width(value->type), anvil_type_bit_width(type), false);
    anvil_instr_t *converted = make(plan, list, op, type, &value, 1);
    return converted ? converted->result : NULL;
}

/* Whether `global` is a lane table of `type` (an internal constant array
 * holding 0, 1, ...), as lane_numbers makes. */
static bool lane_table(const anvil_value_t *global, anvil_type_t *type)
{
    const anvil_value_t *init = global && global->kind == ANVIL_VAL_GLOBAL ? global->data.global.init : NULL;
    if (!init || global->data.global.linkage != ANVIL_LINK_INTERNAL || !global->data.global.is_constant || !anvil_types_equal(global->type, type) ||
        init->kind != ANVIL_VAL_CONST_ARRAY || init->data.aggregate.num_elements != type->data.array.count)
        return false;
    for (size_t k = 0; k < init->data.aggregate.num_elements; k++) {
        const anvil_value_t *element = init->data.aggregate.elements[k];
        if (element->kind != ANVIL_VAL_CONST_INT || element->data.i != (int64_t)k)
            return false;
    }
    return true;
}

/* The lane numbers 0, 1, ... in the integer lanes of `mask`, loaded in
 * `list` from a constant table, one per lane type and count in a module
 * (an internal global named after them).  A table the module lacks is
 * added at the commit (add_lane_table): a failure before it adds nothing. */
static anvil_value_t *lane_numbers(lv_plan *plan, lv_list *list, anvil_type_t *mask)
{
    anvil_ctx_t *ctx = plan->ctx;
    anvil_module_t *module = plan->func->parent;
    anvil_type_t *lane = anvil_type_vector_element(mask), *mask_pointer = anvil_type_ptr(ctx, mask);
    size_t lanes = mask->data.vector.lanes;
    anvil_value_t *numbers[ANVIL_VECTOR_MAX_LANES];
    if (!lane || !mask_pointer || lanes > ANVIL_VECTOR_MAX_LANES)
        return NULL;
    for (size_t k = 0; k < lanes; k++)
        if (!(numbers[k] = anvil_opt_make_const_int(ctx, lane, (int64_t)k)))
            return NULL;
    anvil_type_t *table_type = anvil_type_array(ctx, lane, lanes), *lane_pointer = anvil_type_ptr(ctx, lane);
    anvil_value_t *init = table_type ? anvil_const_array(ctx, lane, numbers, lanes) : NULL, *zero = index_const(plan, 0);
    if (!init || !lane_pointer || !zero)
        return NULL;
    char name[64];
    snprintf(name, sizeof(name), "lanes.%c%ux%zu", lane->is_signed ? 'i' : 'u', anvil_type_bit_width(lane), lanes);
    anvil_value_t *table = anvil_module_lookup_symbol(module, name);
    char numbered[80];
    for (unsigned n = 1; table && !lane_table(table, table_type); n++) {
        snprintf(numbered, sizeof(numbered), "%s.%u", name, n);
        table = anvil_module_lookup_symbol(module, numbered);
    }
    /* A table yet to be added: its place holds a zero until the commit
     * (one per vectorized loop: a masked tail's or an open search's). */
    if (!table && plan->lane_table.address)
        return NULL;
    anvil_value_t *table_ops[] = {table ? table : zero, zero, zero};
    anvil_instr_t *first = make(plan, list, ANVIL_OP_GEP, lane_pointer, table_ops, 3);
    anvil_instr_t *address = first ? make(plan, list, ANVIL_OP_BITCAST, mask_pointer, &first->result, 1) : NULL;
    anvil_instr_t *loaded = address ? make(plan, list, ANVIL_OP_LOAD, mask, &address->result, 1) : NULL;
    if (!loaded)
        return NULL;
    first->aux_type = table_type;
    if (!table) {
        plan->lane_table.type = table_type;
        plan->lane_table.init = init;
        plan->lane_table.address = first;
        snprintf(plan->lane_table.name, sizeof(plan->lane_table.name), "%s", name);
    }
    return loaded->result;
}

/* The lane table lane_numbers left to add, read by its address: the last
 * step before a commit.  False when the table could not be made. */
static bool add_lane_table(lv_plan *plan)
{
    if (!plan->lane_table.address)
        return true;
    /* The initializer checked first, so that once the global exists
     * nothing can fail. */
    anvil_module_t *module = plan->func->parent;
    if (!anvil_global_initializer_valid(module, plan->lane_table.type, plan->lane_table.init))
        return false;
    anvil_value_t *table = anvil_opt_add_internal_global(module, plan->lane_table.name, plan->lane_table.type);
    if (!table)
        return false;
    anvil_global_install_initializer(table, plan->lane_table.init);
    if (!anvil_global_set_constant(table, true))
        return false;
    plan->lane_table.address->operands[0] = table;
    return true;
}

/* After the vector loop, in `list`: each reduction's lanes (those of
 * every body copy) reduced, combined and, from an identity, combined with
 * the start value. */
static bool finish_reductions(lv_plan *plan, lv_list *list, size_t copies, anvil_value_t *const (*lanes_of)[LV_REDUCTION_LIMIT], anvil_value_t **finished)
{
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        const lv_reduction *r = &plan->reductions[reduction];
        plan->origin = r->phi;
        anvil_type_t *scalar = r->phi->result->type, *lane = anvil_type_vector_element(accumulator_vector(plan, r));
        anvil_value_t *total = NULL;
        for (size_t copy = 0; copy < copies; copy++) {
            anvil_instr_t *lanes = make(plan, list, r->reduce, lane, &lanes_of[copy][reduction], 1);
            /* Lanes wider than the accumulator wrap to the same low bits. */
            if (lanes && !anvil_types_equal(lane, scalar))
                lanes = make(plan, list, anvil_opt_resize_op(anvil_type_bit_width(lane), anvil_type_bit_width(scalar), false), scalar, &lanes->result, 1);
            if (lanes && total) {
                anvil_value_t *ops[] = {total, lanes->result};
                lanes = make(plan, list, r->combine, scalar, ops, 2);
            }
            if (!lanes)
                return false;
            total = lanes->result;
        }
        finished[reduction] = total;
        if (!reduction_from_identity(r))
            continue;
        anvil_value_t *combine_ops[] = {r->init, total};
        anvil_instr_t *combined = make(plan, list, r->combine, scalar, combine_ops, 2);
        if (!combined)
            return false;
        finished[reduction] = combined->result;
    }
    plan->origin = NULL;
    return true;
}

/* A make_phi PHI's incoming values, `first` from `from` and `second` from
 * `back`. */
static void set_phi(anvil_instr_t *phi, anvil_value_t *first, anvil_block_t *from, anvil_value_t *second, anvil_block_t *back)
{
    anvil_opt_phi_append(phi, first, from);
    anvil_opt_phi_append(phi, second, back);
}

/* The masked tail's blocks and what the commit links. */
typedef struct {
    lv_list entry, body, join;
    anvil_block_t *body_block, *join_block;
    anvil_instr_t *rest, *index, *accumulators[LV_REDUCTION_LIMIT];
    anvil_instr_t *joined[LV_REDUCTION_LIMIT];
    anvil_value_t *start[LV_REDUCTION_LIMIT], *kept[LV_REDUCTION_LIMIT];
    anvil_value_t *rest_value, *next_rest, *next_index;
} lv_tail;

/* The masked tail (LV_REMAINDER_MASKED), after the vector loop, entered
 * only when its conditions hold (vectorize_loop's guard), leaves at index i
 * (`index`) with the accumulators `ending` (each copy's):
 *     vec.exit:  copies' accumulators combined lane by lane
 *                br i != n, mask.body, mask.join
 *     mask.body: r = phi [n - i, vec.exit], [r - lanes, mask.body]
 *                j = phi [i, vec.exit], [j + lanes, mask.body]
 *                the body on lanes j..j+min(r, lanes)-1, masked
 *                br r > lanes, mask.body, mask.join
 *     mask.join: the accumulators of either path, reduced; the index is n
 *                on both; br vec.join, or with the bypass (plan_bypass)
 *                br exit
 * The scalar loop, entered at n after a masked tail, would run no
 * iteration.  Lanes past the count neither load (they read zero) nor
 * store; an accumulator keeps its lanes there (an accumulated lane adds
 * zero). */
static bool build_tail(lv_plan *plan, lv_tail *tail, lv_list *setup, anvil_value_t *index, anvil_value_t *const (*ending)[LV_REDUCTION_LIMIT],
                       anvil_value_t **finished)
{
    anvil_ctx_t *ctx = plan->ctx;
    anvil_type_t *index_type = plan->phi->result->type;
    anvil_type_t *mask = anvil_type_vector_mask(ctx, plan->vector);
    bool is_signed = index_type->is_signed;
    anvil_value_t *lanes = index_const(plan, (int64_t)plan->lanes);
    tail->body_block = anvil_block_prepare(plan->func, "mask.body");
    tail->join_block = anvil_block_prepare(plan->func, "mask.join");
    if (!mask || !lanes || !tail->body_block || !tail->join_block)
        return false;

    /* vec.exit: the accumulators entering the tail, the remaining count.
     * The tail's control stands for the scalar loop's. */
    plan->origin = plan->header->last;
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        const lv_reduction *r = &plan->reductions[reduction];
        anvil_value_t *total = ending[0][reduction];
        for (size_t copy = 1; copy < copies_of(plan); copy++) {
            anvil_value_t *ops[] = {total, ending[copy][reduction]};
            anvil_instr_t *combined = make(plan, &tail->entry, r->combine, accumulator_vector(plan, r), ops, 2);
            if (!combined)
                return false;
            total = combined->result;
        }
        tail->start[reduction] = total;
    }
    anvil_value_t *rest_ops[] = {plan->limit, index}, *left_ops[] = {index, plan->limit};
    anvil_instr_t *rest = make(plan, &tail->entry, ANVIL_OP_SUB, index_type, rest_ops, 2);
    anvil_instr_t *left = make(plan, &tail->entry, ANVIL_OP_CMP_NE, ctx->type_i1, left_ops, 2);
    anvil_instr_t *branch = left ? make(plan, &tail->entry, ANVIL_OP_BR_COND, NULL, &left->result, 1) : NULL;
    if (!rest || !branch)
        return false;
    branch->true_block = tail->body_block;
    branch->false_block = tail->join_block;
    tail->rest_value = rest->result;

    /* mask.body: the count and its lane mask, then the body. */
    tail->rest = make_phi(plan, index_type);
    tail->index = make_phi(plan, index_type);
    if (!tail->rest || !tail->index)
        return false;
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        if (!(tail->accumulators[reduction] = make_phi(plan, accumulator_vector(plan, &plan->reductions[reduction]))))
            return false;
    }
    anvil_value_t *few_ops[] = {tail->rest->result, lanes};
    anvil_instr_t *few = make(plan, &tail->body, is_signed ? ANVIL_OP_CMP_LT : ANVIL_OP_CMP_ULT, ctx->type_i1, few_ops, 2);
    anvil_value_t *count_ops[] = {few ? few->result : NULL, tail->rest->result, lanes};
    anvil_instr_t *count = few ? make(plan, &tail->body, ANVIL_OP_SELECT, index_type, count_ops, 3) : NULL;
    if (!count)
        return false;
    anvil_value_t *lane_mask = NULL;
    if (plan->tail_mask) {
        anvil_type_t *lane = anvil_type_vector_element(mask);
        anvil_value_t *numbers = lane_numbers(plan, setup, mask);
        anvil_value_t *count_lane = numbers ? convert_count(plan, &tail->body, count->result, lane) : NULL;
        anvil_instr_t *counts = count_lane ? make(plan, &tail->body, ANVIL_OP_SPLAT, mask, &count_lane, 1) : NULL;
        anvil_value_t *below_ops[] = {counts ? counts->result : NULL, numbers};
        anvil_instr_t *below = counts ? make(plan, &tail->body, ANVIL_OP_CMP_GT, mask, below_ops, 2) : NULL;
        if (!below)
            return false;
        lane_mask = below->result;
    }
    anvil_value_t *zero = NULL;
    for (size_t reduction = 0; reduction < plan->num_reductions && !zero; reduction++) {
        if (plan->reductions[reduction].accumulate == ANVIL_OP_NOP)
            continue;
        anvil_value_t *nothing = anvil_opt_make_const_int(ctx, plan->element, 0);
        anvil_instr_t *zeros = nothing ? make(plan, setup, ANVIL_OP_SPLAT, plan->vector, &nothing, 1) : NULL;
        if (!zeros)
            return false;
        zero = zeros->result;
    }
    anvil_value_t *accumulator_values[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0}, *updated[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0};
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++)
        accumulator_values[0][reduction] = tail->accumulators[reduction]->result;
    anvil_value_t *no_hits[LV_CHAIN_LIMIT] = {0};
    anvil_value_t *firsts[LV_INTERLEAVE] = {tail->index->result};
    plan->control = plan->tail_count ? count->result : lane_mask;
    plan->lane_mask = lane_mask;
    plan->zero = zero;
    bool built = build_body(plan, &tail->body, setup, 1, firsts, no_hits, (anvil_value_t *const (*)[LV_REDUCTION_LIMIT])accumulator_values, updated);
    plan->control = plan->lane_mask = plan->zero = NULL;
    if (!built)
        return false;
    plan->origin = plan->header->last;
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        const lv_reduction *r = &plan->reductions[reduction];
        tail->kept[reduction] = updated[0][reduction];
        if (r->accumulate != ANVIL_OP_NOP)
            continue;
        anvil_value_t *keep_ops[] = {lane_mask, updated[0][reduction], tail->accumulators[reduction]->result};
        plan->origin = r->phi;
        anvil_instr_t *keep = make(plan, &tail->body, ANVIL_OP_SELECT, accumulator_vector(plan, r), keep_ops, 3);
        plan->origin = plan->header->last;
        if (!keep)
            return false;
        tail->kept[reduction] = keep->result;
    }
    anvil_value_t *more_ops[] = {tail->rest->result, lanes}, *step_ops[] = {tail->index->result, lanes};
    anvil_instr_t *next_rest = make(plan, &tail->body, ANVIL_OP_SUB, index_type, more_ops, 2);
    anvil_instr_t *next_index = make(plan, &tail->body, ANVIL_OP_ADD, index_type, step_ops, 2);
    anvil_instr_t *more = make(plan, &tail->body, is_signed ? ANVIL_OP_CMP_GT : ANVIL_OP_CMP_UGT, ctx->type_i1, more_ops, 2);
    anvil_instr_t *again = more ? make(plan, &tail->body, ANVIL_OP_BR_COND, NULL, &more->result, 1) : NULL;
    if (!again || !next_rest || !next_index)
        return false;
    again->true_block = tail->body_block;
    again->false_block = tail->join_block;
    tail->next_rest = next_rest->result;
    tail->next_index = next_index->result;

    /* mask.join: the accumulators of either path, reduced. */
    anvil_value_t *joined_values[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0};
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        if (!(tail->joined[reduction] = make_phi(plan, accumulator_vector(plan, &plan->reductions[reduction]))))
            return false;
        joined_values[0][reduction] = tail->joined[reduction]->result;
    }
    return finish_reductions(plan, &tail->join, 1, (anvil_value_t *const (*)[LV_REDUCTION_LIMIT])joined_values, finished);
}

/* The scalar loop's exit, entered from mask.join too after a masked tail
 * (the scalar loop would run no iteration): there PHIs take the header's
 * values read after the loop, from the header or from mask.join (the
 * index: n). */
typedef struct {
    anvil_block_t *exit;
    anvil_instr_t *phis[1 + LV_REDUCTION_LIMIT];
    anvil_value_t *replaced[1 + LV_REDUCTION_LIMIT];
    size_t count;
    bool failed;
} lv_bypass;

/* Whether a block outside the scalar loop reads `value`. */
static bool read_after_loop(const lv_plan *plan, const anvil_value_t *value)
{
    for (const anvil_block_t *block = plan->func->blocks; block; block = block->next) {
        if (in_scalar_loop(plan, block))
            continue;
        for (const anvil_instr_t *instr = block->first; instr; instr = instr->next)
            for (size_t operand = 0; operand < instr->num_operands; operand++)
                if (instr->operands[operand] == value)
                    return true;
    }
    return false;
}

/* The bypass, where the loop's exit has no PHI and no other predecessor
 * (so the header's values are what reaches it) and the header's other
 * instructions are not read after the loop; `failed` on an allocation
 * failure. */
static bool plan_bypass(lv_plan *plan, const lv_tail *tail, anvil_value_t *const *finished, lv_bypass *bypass)
{
    const anvil_instr_t *branch = plan->header->last;
    anvil_block_t *exit = branch->true_block == plan->chain[0] ? branch->false_block : branch->true_block;
    if (!exit || !exit->first || exit->first->op == ANVIL_OP_PHI || anvil_opt_entered_from_other(plan->func, exit, plan->header))
        return false;
    for (const anvil_instr_t *instr = plan->header->first; instr; instr = instr->next)
        if (instr->op != ANVIL_OP_PHI && instr->result && read_after_loop(plan, instr->result))
            return false;
    for (size_t value = 0; value <= plan->num_reductions; value++) {
        anvil_instr_t *phi = value ? plan->reductions[value - 1].phi : plan->phi;
        if (!read_after_loop(plan, phi->result))
            continue;
        anvil_instr_t *merged = anvil_opt_make_phi(plan->ctx, phi->result->type, 2, "vec.done");
        if (!merged) {
            bypass->failed = true;
            return false;
        }
        anvil_opt_phi_append(merged, phi->result, plan->header);
        anvil_opt_phi_append(merged, value ? finished[value - 1] : plan->limit, tail->join_block);
        bypass->replaced[bypass->count] = phi->result;
        bypass->phis[bypass->count++] = merged;
    }
    bypass->exit = exit;
    return true;
}

/* Places the bypass's PHIs and reads them after the loop. */
static void commit_bypass(lv_plan *plan, const lv_bypass *bypass)
{
    for (size_t at = 0; at < bypass->count; at++)
        anvil_opt_insert_before(bypass->exit->first, bypass->phis[at]);
    for (anvil_block_t *block = plan->func->blocks; block; block = block->next) {
        if (in_scalar_loop(plan, block))
            continue;
        for (anvil_instr_t *instr = block->first; instr; instr = instr->next) {
            bool merged = false;
            for (size_t at = 0; at < bypass->count && !merged; at++)
                merged = instr == bypass->phis[at];
            for (size_t operand = 0; operand < instr->num_operands && !merged; operand++)
                for (size_t at = 0; at < bypass->count; at++)
                    if (instr->operands[operand] == bypass->replaced[at])
                        instr->operands[operand] = bypass->phis[at]->result;
        }
    }
}

/* Builds, in front of the scalar loop:
 *     preheader:  end and checks (vector_end); br checks & start != end,
 *                 vec.setup, vec.join
 *     vec.setup:  the broadcasts and accumulators' identities; br vec.header
 *     vec.header: i = phi [start, vec.setup], [i + lanes, last vec.body]
 *                 br i != end, vec.body.0, vec.exit
 *     vec.body.j: chain[j]'s work on lanes i..i+lanes-1; at an early exit
 *                 br any lane leaves, vec.exit, vec.body.j+1
 *     vec.exit:   the accumulators reduced; br vec.join
 *     vec.join:   i = phi [start, preheader], [i, vec.exit] (accumulators
 *                 likewise); br header (the scalar loop, from i)
 * A trip too short for one vector iteration skips the vector setup.  The
 * scalar loop runs the remainder, and redoes the vector iteration in which
 * a lane left, taking the original exit; or a masked tail after vec.exit
 * runs the remainder (build_tail: vec.join then takes n and the reduced
 * accumulators from mask.join, which goes to the loop's exit instead
 * where it can, plan_bypass); or the scalar loop is left to the next round
 * for a narrower epilogue. */
static anvil_pass_result_t vectorize_loop(lv_plan *plan)
{
    anvil_ctx_t *ctx = plan->ctx;
    size_t blocks = plan->chain_count;
    lv_list *setup = calloc(1, sizeof(*setup));
    lv_list *bodies = calloc(blocks, sizeof(*bodies));
    anvil_block_t *vector_bodies[LV_CHAIN_LIMIT] = {0};
    anvil_value_t *hits[LV_CHAIN_LIMIT] = {0};
    /* Per body copy (see interleave). */
    anvil_instr_t *accumulators[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0};
    anvil_value_t *accumulator_values[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0}, *identities[LV_REDUCTION_LIMIT] = {0};
    anvil_value_t *updated[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0}, *finished[LV_REDUCTION_LIMIT] = {0};
    size_t copies = plan->interleave;
    bool masked = plan->remainder == LV_REMAINDER_MASKED;
    lv_list *exit_list = masked ? NULL : calloc(1, sizeof(*exit_list));
    lv_tail *tail = masked ? calloc(1, sizeof(*tail)) : NULL;
    lv_list *entry = calloc(1, sizeof(*entry));
    anvil_instr_t *joined[LV_REDUCTION_LIMIT] = {0};
    anvil_pass_result_t result = ANVIL_PASS_RUN_ERROR;
    if (!setup || !bodies || !entry || (masked ? !tail : !exit_list))
        goto done;

    /* Source locations: the guard, the identities and vec.setup's branch
     * stand for the preheader's branch and take its location, the body's
     * operations (and the broadcasts they read) their scalar instruction's,
     * the vector loop's control the scalar loop's. */
    plan->origin = plan->preheader->last;
    /* Accumulators: a vector PHI from the identity (min/max: from the start
     * value), reduced and combined with the start value after the loop. */
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        const lv_reduction *r = &plan->reductions[reduction];
        anvil_type_t *vector = accumulator_vector(plan, r);
        anvil_value_t *identity = accumulator_identity(plan, r);
        anvil_instr_t *splat = identity ? make(plan, setup, ANVIL_OP_SPLAT, vector, &identity, 1) : NULL;
        if (!splat)
            goto done;
        identities[reduction] = splat->result;
        for (size_t copy = 0; copy < copies; copy++) {
            if (!(accumulators[copy][reduction] = make_phi(plan, vector)))
                goto done;
            accumulator_values[copy][reduction] = accumulators[copy][reduction]->result;
        }
    }

    anvil_value_t *checks = NULL;
    anvil_value_t *end = vector_end(plan, entry, &checks);
    anvil_type_t *index_type = plan->phi->result->type;
    anvil_instr_t *index = make_phi(plan, index_type), *resumed = anvil_opt_make_phi(ctx, index_type, 2, "vec.resumed");
    anvil_block_t *vector_setup = anvil_block_prepare(plan->func, "vec.setup");
    anvil_block_t *vector_header = anvil_block_prepare(plan->func, "vec.header");
    anvil_block_t *vector_exit = anvil_block_prepare(plan->func, "vec.exit");
    anvil_block_t *vector_join = anvil_block_prepare(plan->func, "vec.join");
    if (!end || !index || !resumed || !vector_setup || !vector_header || !vector_exit || !vector_join)
        goto done;
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        if (!(joined[reduction] = anvil_opt_make_phi(ctx, plan->reductions[reduction].phi->result->type, 2, "vec.joined")))
            goto done;
    }
    /* The index stays below the vector end, which lies between the start
     * and n where the preheader's guard enters the vector loop (vector_end's
     * conditions), a multiple of lanes * copies from the start:
     * i + k * lanes and the step are exact where the scalar step is, or
     * where i < n bounds it (an order compares by its type's signedness,
     * anvil_sem_cmp_types).  Only a loop without early exits has copies
     * (interleave), so the scalar loop takes every lane's step.  Loop
     * strength reduction then widens the index and turns its accesses into
     * streams (open searches, with no end, are vectorize_open's). */
    bool exact = plan->increment->no_wrap || plan->bounded;
    anvil_value_t *firsts[LV_INTERLEAVE] = {0};
    plan->origin = plan->increment;
    for (size_t copy = 0; copy < copies; copy++) {
        /* Copy k works on lanes i + k * lanes onwards. */
        firsts[copy] = index->result;
        if (copy) {
            anvil_value_t *ops[] = {index->result, index_const(plan, (int64_t)(plan->lanes * copy))};
            anvil_instr_t *offset = make(plan, &bodies[0], ANVIL_OP_ADD, index_type, ops, 2);
            if (!offset)
                goto done;
            offset->no_wrap = exact;
            firsts[copy] = offset->result;
        }
    }
    lv_map invariants = {0};
    plan->invariants = &invariants;
    bool body_built = plan->mixed ? build_mixed_body(plan, &bodies[0], setup, firsts[0])
                                  : build_body(plan, bodies, setup, copies, firsts, hits,
                                               (anvil_value_t *const (*)[LV_REDUCTION_LIMIT])accumulator_values, updated);
    if (body_built && masked)
        body_built = build_tail(plan, tail, setup, index->result, (anvil_value_t *const (*)[LV_REDUCTION_LIMIT])accumulator_values, finished);
    else if (body_built)
        body_built = finish_reductions(plan, exit_list, copies, (anvil_value_t *const (*)[LV_REDUCTION_LIMIT])accumulator_values, finished);
    plan->invariants = NULL;
    plan->origin = NULL;
    if (!body_built)
        goto done;
    for (size_t block = 0; block < blocks; block++) {
        if (!(vector_bodies[block] = anvil_block_prepare(plan->func, "vec.body")))
            goto done;
    }

    /* Terminators: early-exit tests, the latch's step and back edge, the
     * header's trip test, the exit's (or the masked tail's) resumption of
     * the scalar loop and the guard. */
    anvil_instr_t *exits[LV_CHAIN_LIMIT] = {0};
    for (size_t block = 0; block + 1 < blocks; block++) {
        plan->origin = plan->chain[block]->last;
        if (!(exits[block] = make(plan, &bodies[block], ANVIL_OP_BR_COND, NULL, &hits[block], 1)))
            goto done;
        exits[block]->true_block = vector_exit;
        exits[block]->false_block = vector_bodies[block + 1];
    }
    lv_list *last = &bodies[blocks - 1];
    anvil_value_t *step_ops[] = {index->result, index_const(plan, (int64_t)(plan->lanes * copies))};
    plan->origin = plan->increment;
    anvil_instr_t *step = make(plan, last, ANVIL_OP_ADD, index_type, step_ops, 2);
    plan->origin = latch(plan)->last;
    anvil_instr_t *back = make(plan, last, ANVIL_OP_BR, NULL, NULL, 0);
    if (step)
        step->no_wrap = exact;
    anvil_value_t *more_ops[] = {index->result, end}, *any_ops[] = {plan->start, end};
    plan->origin = plan->header->last;
    anvil_instr_t *more = make(plan, setup, ANVIL_OP_CMP_NE, ctx->type_i1, more_ops, 2);
    anvil_instr_t *test = more ? make(plan, setup, ANVIL_OP_BR_COND, NULL, &more->result, 1) : NULL;
    /* After a masked tail the index is n: its join leaves the loop where
     * the bypass can, else resumes the scalar loop (which runs no
     * iteration). */
    lv_bypass bypass = {0};
    bool bypassed = masked && plan_bypass(plan, tail, finished, &bypass);
    anvil_instr_t *resume = bypass.failed ? NULL : make(plan, masked ? &tail->join : exit_list, ANVIL_OP_BR, NULL, NULL, 0);
    plan->origin = plan->preheader->last;
    anvil_instr_t *enter = make(plan, setup, ANVIL_OP_BR, NULL, NULL, 0);
    anvil_instr_t *any = make(plan, entry, ANVIL_OP_CMP_NE, ctx->type_i1, any_ops, 2);
    anvil_value_t *runs = any ? all_of(plan, entry, checks, any->result) : NULL;
    anvil_instr_t *guard = runs ? make(plan, entry, ANVIL_OP_BR_COND, NULL, &runs, 1) : NULL;
    anvil_instr_t *proceed = make(plan, entry, ANVIL_OP_BR, NULL, NULL, 0);
    if (!step || !back || !test || !resume || !enter || !guard || !proceed)
        goto done;
    back->true_block = vector_header;
    test->true_block = vector_bodies[0];
    test->false_block = vector_exit;
    resume->true_block = bypassed ? bypass.exit : vector_join;
    enter->true_block = vector_header;
    guard->true_block = vector_setup;
    guard->false_block = vector_join;
    proceed->true_block = plan->header;
    if (!add_lane_table(plan))
        goto done;

    /* Commit. */
    for (size_t item = 0; item < entry->count; item++) {
        anvil_instr_t *instr = entry->items[item];
        if (instr != guard && instr != proceed)
            anvil_opt_insert_before(plan->preheader->last, instr);
    }
    anvil_opt_erase_instr(plan->preheader->last);
    anvil_block_append_prepared(plan->preheader, guard);
    for (size_t item = 0; item < setup->count; item++) {
        anvil_instr_t *instr = setup->items[item];
        if (instr != more && instr != test && instr != enter)
            anvil_block_append_prepared(vector_setup, instr);
    }
    anvil_block_append_prepared(vector_setup, enter);

    set_phi(index, plan->start, vector_setup, step->result, vector_bodies[blocks - 1]);
    anvil_block_append_prepared(vector_header, index);
    for (size_t copy = 0; copy < copies; copy++) {
        for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
            anvil_instr_t *phi = accumulators[copy][reduction];
            set_phi(phi, identities[reduction], vector_setup, updated[copy][reduction], vector_bodies[blocks - 1]);
            anvil_block_append_prepared(vector_header, phi);
        }
    }
    anvil_block_append_prepared(vector_header, more);
    anvil_block_append_prepared(vector_header, test);
    for (size_t block = 0; block < blocks; block++) {
        for (size_t item = 0; item < bodies[block].count; item++)
            anvil_block_append_prepared(vector_bodies[block], bodies[block].items[item]);
    }
    lv_list *exit_items = masked ? &tail->entry : exit_list;
    for (size_t item = 0; item < exit_items->count; item++)
        anvil_block_append_prepared(vector_exit, exit_items->items[item]);

    /* vec.join's second entry: from vec.exit with the vector index, or
     * from mask.join with n, unless the bypass takes mask.join to the
     * exit. */
    anvil_block_t *joining = vector_exit;
    anvil_value_t *index_out = index->result;
    if (masked) {
        set_phi(tail->rest, tail->rest_value, vector_exit, tail->next_rest, tail->body_block);
        set_phi(tail->index, index->result, vector_exit, tail->next_index, tail->body_block);
        anvil_block_append_prepared(tail->body_block, tail->rest);
        anvil_block_append_prepared(tail->body_block, tail->index);
        for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
            set_phi(tail->accumulators[reduction], tail->start[reduction], vector_exit, tail->kept[reduction], tail->body_block);
            anvil_block_append_prepared(tail->body_block, tail->accumulators[reduction]);
        }
        for (size_t item = 0; item < tail->body.count; item++)
            anvil_block_append_prepared(tail->body_block, tail->body.items[item]);
        for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
            set_phi(tail->joined[reduction], tail->start[reduction], vector_exit, tail->kept[reduction], tail->body_block);
            anvil_block_append_prepared(tail->join_block, tail->joined[reduction]);
        }
        for (size_t item = 0; item < tail->join.count; item++)
            anvil_block_append_prepared(tail->join_block, tail->join.items[item]);
        joining = bypassed ? NULL : tail->join_block;
        index_out = plan->limit;
    }
    anvil_opt_phi_append(resumed, plan->start, plan->preheader);
    if (joining)
        anvil_opt_phi_append(resumed, index_out, joining);
    anvil_block_append_prepared(vector_join, resumed);
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        anvil_opt_phi_append(joined[reduction], plan->reductions[reduction].init, plan->preheader);
        if (joining)
            anvil_opt_phi_append(joined[reduction], finished[reduction], joining);
        anvil_block_append_prepared(vector_join, joined[reduction]);
    }
    anvil_block_append_prepared(vector_join, proceed);

    for (size_t item = 0; item < 2; item++) {
        if (plan->phi->phi_blocks[item] == plan->preheader) {
            plan->phi->phi_blocks[item] = vector_join;
            plan->phi->operands[item] = resumed->result;
        }
    }
    for (size_t reduction = 0; reduction < plan->num_reductions; reduction++) {
        anvil_instr_t *phi = plan->reductions[reduction].phi;
        for (size_t item = 0; item < 2; item++) {
            if (phi->phi_blocks[item] == plan->preheader) {
                phi->phi_blocks[item] = vector_join;
                phi->operands[item] = joined[reduction]->result;
            }
        }
    }
    if (bypassed)
        commit_bypass(plan, &bypass);

    anvil_block_t *anchor = plan->preheader;
    anvil_func_insert_block_after(plan->func, anchor, vector_setup);
    anchor = vector_setup;
    anvil_func_insert_block_after(plan->func, anchor, vector_header);
    anchor = vector_header;
    for (size_t block = 0; block < blocks; block++) {
        anvil_func_insert_block_after(plan->func, anchor, vector_bodies[block]);
        anchor = vector_bodies[block];
    }
    anvil_func_insert_block_after(plan->func, anchor, vector_exit);
    anchor = vector_exit;
    if (masked) {
        anvil_func_insert_block_after(plan->func, anchor, tail->body_block);
        anvil_func_insert_block_after(plan->func, tail->body_block, tail->join_block);
        anchor = tail->join_block;
    }
    anvil_func_insert_block_after(plan->func, anchor, vector_join);
    /* The scalar loop: done with, or left to a narrower vector loop that
     * runs fewer than one step of this one. */
    bool narrower = plan->remainder == LV_REMAINDER_NARROWER;
    plan->header->vectorized = !narrower;
    plan->header->remainder_bytes = narrower ? (uint16_t)plan->remainder_bytes : 0;
    plan->header->remainder_trips = narrower ? (uint16_t)(plan->lanes * copies - 1) : 0;
    plan->header->remainder_checked = narrower ? checks : NULL;
    anvil_func_invalidate_cfg(plan->func);
    result = ANVIL_PASS_RUN_CHANGED;

done:
    plan->invariants = NULL;
    plan->origin = NULL;
    free(setup);
    free(bodies);
    free(exit_list);
    free(tail);
    free(entry);
    return result;
}

/* An open search walking a pointer, p = phi [base, preheader], [p + 1
 * element, latch], read through p in the header: p becomes base + i over a
 * pointer-wide index i, the form match_open_loop takes.  Only where the
 * target compares vectors of the element and its aligned vectors cannot
 * fault past a readable byte (vector_costs); a loop left scalar keeps the
 * index, which late loop strength reduction makes a stream again where
 * that pays. */
static anvil_pass_result_t index_pointer_search(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t index)
{
    const anvil_loop_info_t *loop = &loops->loops[index];
    if (loop->latch_count != 1 || loop->preheader == SIZE_MAX || loop->member_count != 2 || loop->exit_edge_count != 1)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_block_t *header = cfg->blocks[loop->header], *preheader = cfg->blocks[loop->preheader];
    anvil_instr_t *phi = header->first, *branch = header->last;
    if (header->vectorized || !phi || phi->op != ANVIL_OP_PHI || phi->num_phi_incoming != 2 || (phi->next && phi->next->op == ANVIL_OP_PHI) ||
        !phi->result || phi->result->type->kind != ANVIL_TYPE_PTR || !branch || branch->op != ANVIL_OP_BR_COND || !preheader->last ||
        preheader->last->op != ANVIL_OP_BR)
        return ANVIL_PASS_RUN_UNCHANGED;
    anvil_value_t *base = NULL, *next = NULL;
    anvil_block_t *latch_block = NULL;
    for (size_t item = 0; item < 2; item++) {
        if (phi->phi_blocks[item] == preheader)
            base = phi->operands[item];
        else {
            next = phi->operands[item];
            latch_block = phi->phi_blocks[item];
        }
    }
    anvil_instr_t *step = next && next->kind == ANVIL_VAL_INSTR ? next->data.instr : NULL;
    anvil_type_t *element = step ? step->aux_type : NULL;
    if (!base || !step || step->op != ANVIL_OP_GEP || step->num_operands != 2 || step->operands[0] != phi->result || !anvil_opt_is_int_constant(step->operands[1], 1) ||
        step->parent != latch_block || latch_block == header || !element || !anvil_type_is_integer(element) ||
        !anvil_types_equal(phi->result->type->data.pointee, element))
        return ANVIL_PASS_RUN_UNCHANGED;
    /* The header reads the element through p; the step feeds the PHI alone. */
    bool read = false;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
        for (const anvil_instr_t *user = block->first; user; user = user->next)
            for (size_t o = 0; o < user->num_operands; o++) {
                if (user->operands[o] == step->result && user != phi)
                    return ANVIL_PASS_RUN_UNCHANGED;
                read |= user->operands[o] == phi->result && user->op == ANVIL_OP_LOAD && user->parent == header;
            }
    anvil_ctx_t *ctx = func->owner_ctx;
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    if (!read || !arch)
        return ANVIL_PASS_RUN_UNCHANGED;
    /* Some width the search may read (vector_costs) and compare. */
    bool searchable = false;
    for (size_t bytes = 0; !searchable && anvil_opt_next_vector_width(ctx, element, &bytes) && bytes <= arch->access_fault_granularity;) {
        anvil_type_t *vector = anvil_type_vector(ctx, element, bytes / element->size);
        if (!vector)
            return ANVIL_PASS_RUN_ERROR;
        searchable = anvil_vector_operation_cost(ctx, ANVIL_OP_CMP_EQ, vector) && anvil_vector_operation_cost(ctx, ANVIL_OP_LOAD, vector);
    }
    if (!searchable)
        return ANVIL_PASS_RUN_UNCHANGED;

    anvil_type_t *index_type = anvil_address_integer(ctx, true);
    anvil_value_t *zero = anvil_opt_make_const_int(ctx, index_type, 0), *one = anvil_opt_make_const_int(ctx, index_type, 1);
    anvil_instr_t *counter = zero && one ? anvil_opt_make_phi(ctx, index_type, 2, "search.index") : NULL;
    anvil_instr_t *advance = counter ? anvil_instr_create(ctx, ANVIL_OP_ADD, index_type, "search.next") : NULL;
    anvil_instr_t *address = advance ? anvil_instr_create(ctx, ANVIL_OP_GEP, phi->result->type, "search.at") : NULL;
    if (!address || !anvil_instr_add_operand(advance, counter->result) || !anvil_instr_add_operand(advance, one) || !anvil_instr_add_operand(address, base) ||
        !anvil_instr_add_operand(address, counter->result))
        return ANVIL_PASS_RUN_ERROR;
    /* Everything allocated: the rewrite below cannot fail. */
    anvil_opt_phi_append(counter, zero, preheader);
    advance->no_wrap = true;
    address->aux_type = element;
    anvil_opt_insert_before(header->first, counter);
    anvil_opt_insert_before(step, advance);
    anvil_instr_t *after = phi->next;
    anvil_opt_insert_before(after, address);
    anvil_opt_phi_append(counter, advance->result, latch_block);
    anvil_opt_replace_uses_in_func(func, phi->result, address->result);
    anvil_opt_erase_instr(step);
    anvil_opt_erase_instr(phi);
    return ANVIL_PASS_RUN_CHANGED;
}

/* An open search (match_open_loop).  The preheader computes the stream's
 * first address a, off = (a mod V) / size, the elements before base[start]
 * in its aligned vector, and the vector loop's first index start - off;
 * the loop runs when that index does not wrap below start and a is
 * element-aligned (otherwise the scalar loop runs alone).  Every vector
 * is aligned, so it lies within one protection block holding an element
 * the scalar loop would read (vector_costs).  The first vector may leave
 * only on lanes from off on (lane numbers, a constant vector, against
 * off); the later ones on any.  A vector holding a leaving lane resumes
 * the scalar loop at its first index (at start for the first vector),
 * which finds the exact one. */
static anvil_pass_result_t vectorize_open(lv_plan *plan)
{
    anvil_ctx_t *ctx = plan->ctx;
    lv_list *setup = calloc(1, sizeof(*setup)), *bodies = calloc(2, sizeof(*bodies)), *tail = calloc(1, sizeof(*tail));
    anvil_value_t *hits[LV_CHAIN_LIMIT] = {0};
    anvil_value_t *no_accumulators[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0}, *no_updates[LV_INTERLEAVE][LV_REDUCTION_LIMIT] = {0};
    anvil_pass_result_t result = ANVIL_PASS_RUN_ERROR;
    if (!setup || !bodies || !tail || plan->chain_count != 2)
        goto done;

    anvil_type_t *index_type = plan->phi->result->type;
    anvil_type_t *mask = anvil_type_vector_mask(ctx, plan->vector);
    anvil_type_t *lane = mask ? anvil_type_vector_element(mask) : NULL;
    anvil_type_t *mask_pointer = mask ? anvil_type_ptr(ctx, mask) : NULL;
    anvil_type_t *address_type = anvil_address_integer(ctx, true);
    size_t size = plan->element->size, lanes = plan->lanes;
    unsigned log2 = 0;
    while (((size_t)1 << log2) < size)
        log2++;
    if (!lane || !mask_pointer || lanes > ANVIL_VECTOR_MAX_LANES)
        goto done;

    /* off, the first index and whether the vector loop may run. */
    anvil_value_t *address = stream_address(plan, setup, plan->streams[0], plan->start, address_type);
    anvil_value_t *low_ops[] = {address, anvil_opt_make_const_int(ctx, address_type, (int64_t)plan->vector->size - 1)};
    anvil_instr_t *low = address ? make(plan, setup, ANVIL_OP_AND, address_type, low_ops, 2) : NULL;
    anvil_value_t *shift_ops[] = {low ? low->result : NULL, anvil_opt_make_const_int(ctx, address_type, log2)};
    anvil_instr_t *off = low && log2 ? make(plan, setup, ANVIL_OP_SHR, address_type, shift_ops, 2) : low;
    anvil_value_t *off_index = off ? convert_count(plan, setup, off->result, index_type) : NULL;
    anvil_value_t *first_ops[] = {plan->start, off_index};
    anvil_instr_t *first = off_index ? make(plan, setup, ANVIL_OP_SUB, index_type, first_ops, 2) : NULL;
    anvil_value_t *below_ops[] = {first ? first->result : NULL, plan->start};
    anvil_instr_t *no_wrap = first ? make(plan, setup, index_type->is_signed ? ANVIL_OP_CMP_LE : ANVIL_OP_CMP_ULE, ctx->type_i1, below_ops, 2) : NULL;
    anvil_value_t *may_run = no_wrap ? no_wrap->result : NULL;
    if (may_run && size > 1) {
        anvil_value_t *odd_ops[] = {address, anvil_opt_make_const_int(ctx, address_type, (int64_t)size - 1)};
        anvil_instr_t *odd = make(plan, setup, ANVIL_OP_AND, address_type, odd_ops, 2);
        anvil_value_t *even_ops[] = {odd ? odd->result : NULL, anvil_opt_make_const_int(ctx, address_type, 0)};
        anvil_instr_t *even = odd ? make(plan, setup, ANVIL_OP_CMP_EQ, ctx->type_i1, even_ops, 2) : NULL;
        may_run = even ? all_of(plan, setup, may_run, even->result) : NULL;
    }

    /* The first vector's lanes from off on: lane numbers >= off. */
    anvil_value_t *numbers = may_run ? lane_numbers(plan, setup, mask) : NULL;
    anvil_value_t *off_lane = numbers ? convert_count(plan, setup, off->result, lane) : NULL;
    anvil_instr_t *offs = off_lane ? make(plan, setup, ANVIL_OP_SPLAT, mask, &off_lane, 1) : NULL;
    anvil_value_t *from_ops[] = {numbers, offs ? offs->result : NULL};
    anvil_instr_t *first_keep = offs ? make(plan, setup, ANVIL_OP_CMP_GE, mask, from_ops, 2) : NULL;
    anvil_value_t *all_lanes = anvil_opt_make_const_int(ctx, lane, -1);
    anvil_instr_t *every = first_keep && all_lanes ? make(plan, setup, ANVIL_OP_SPLAT, mask, &all_lanes, 1) : NULL;

    /* The vector loop: header (index, mask), the header's lanes and exit
     * test, the latch's step. */
    anvil_instr_t *index = every ? make_phi(plan, index_type) : NULL;
    anvil_instr_t *keep = index ? make_phi(plan, mask) : NULL;
    anvil_block_t *vector_header = anvil_block_prepare(plan->func, "vec.header");
    anvil_block_t *vector_bodies[2] = {anvil_block_prepare(plan->func, "vec.body"), anvil_block_prepare(plan->func, "vec.body")};
    anvil_block_t *vector_exit = anvil_block_prepare(plan->func, "vec.exit");
    if (!keep || !vector_header || !vector_bodies[0] || !vector_bodies[1] || !vector_exit)
        goto done;
    plan->keep = keep->result;
    anvil_value_t *firsts[LV_INTERLEAVE] = {index->result};
    lv_map invariants = {0};
    plan->invariants = &invariants;
    bool body_built = build_body(plan, bodies, setup, 1, firsts, hits, (anvil_value_t *const (*)[LV_REDUCTION_LIMIT])no_accumulators, no_updates);
    plan->invariants = NULL;
    plan->origin = NULL;
    plan->keep = NULL;
    if (!body_built || !hits[0])
        goto done;
    /* The vector loop's control takes the scalar loop's locations: its
     * header's test, step and back edge (the setup takes the preheader
     * branch's, anvil_opt_insert_before). */
    lv_list head = {.count = 0};
    plan->origin = plan->header->last;
    anvil_instr_t *enter = make(plan, &head, ANVIL_OP_BR, NULL, NULL, 0);
    anvil_instr_t *leave = make(plan, &bodies[0], ANVIL_OP_BR_COND, NULL, &hits[0], 1);
    anvil_value_t *step_ops[] = {index->result, index_const(plan, (int64_t)lanes)};
    plan->origin = plan->increment;
    anvil_instr_t *step = make(plan, &bodies[1], ANVIL_OP_ADD, index_type, step_ops, 2);
    plan->origin = latch(plan)->last;
    anvil_instr_t *back = step ? make(plan, &bodies[1], ANVIL_OP_BR, NULL, NULL, 0) : NULL;
    anvil_value_t *at_first_ops[] = {index->result, first->result};
    plan->origin = plan->header->last;
    anvil_instr_t *at_first = make(plan, tail, ANVIL_OP_CMP_EQ, ctx->type_i1, at_first_ops, 2);
    anvil_value_t *resume_ops[] = {at_first ? at_first->result : NULL, plan->start, index->result};
    anvil_instr_t *resume = at_first ? make(plan, tail, ANVIL_OP_SELECT, index_type, resume_ops, 3) : NULL;
    anvil_instr_t *rejoin = resume ? make(plan, tail, ANVIL_OP_BR, NULL, NULL, 0) : NULL;
    plan->origin = NULL;
    if (!enter || !leave || !back || !rejoin)
        goto done;
    enter->true_block = vector_bodies[0];
    leave->true_block = vector_exit;
    leave->false_block = vector_bodies[1];
    back->true_block = vector_header;
    rejoin->true_block = plan->header;

    /* Room for the preheader branch's condition and the scalar PHI's
     * third incoming value: nothing allocates once the commit begins. */
    anvil_instr_t *entry = plan->preheader->last, *scalar = plan->phi;
    if (!anvil_instr_reserve_operands(entry, 1) || !anvil_opt_phi_reserve(ctx, scalar, scalar->num_phi_incoming + 1) || !add_lane_table(plan))
        goto done;

    /* Commit. */
    for (size_t item = 0; item < setup->count; item++)
        anvil_opt_insert_before(entry, setup->items[item]);
    entry->operands[entry->num_operands++] = may_run;
    entry->op = ANVIL_OP_BR_COND;
    anvil_branch_drop_weights(entry);
    entry->true_block = vector_header;
    entry->false_block = plan->header;

    anvil_instr_t *phis[2] = {index, keep};
    anvil_value_t *initial[2] = {first->result, first_keep->result}, *again[2] = {step->result, every->result};
    for (size_t p = 0; p < 2; p++) {
        set_phi(phis[p], initial[p], plan->preheader, again[p], vector_bodies[1]);
        anvil_block_append_prepared(vector_header, phis[p]);
    }
    anvil_block_append_prepared(vector_header, enter);
    for (size_t block = 0; block < 2; block++)
        for (size_t item = 0; item < bodies[block].count; item++)
            anvil_block_append_prepared(vector_bodies[block], bodies[block].items[item]);
    for (size_t item = 0; item < tail->count; item++)
        anvil_block_append_prepared(vector_exit, tail->items[item]);

    anvil_block_t *anchor = plan->preheader;
    anvil_func_insert_block_after(plan->func, anchor, vector_header);
    anvil_func_insert_block_after(plan->func, vector_header, vector_bodies[0]);
    anvil_func_insert_block_after(plan->func, vector_bodies[0], vector_bodies[1]);
    anvil_func_insert_block_after(plan->func, vector_bodies[1], vector_exit);
    /* The scalar loop: from the preheader as before, or resumed (room
     * reserved above). */
    scalar->operands[scalar->num_operands++] = resume->result;
    scalar->phi_blocks[scalar->num_phi_incoming++] = vector_exit;
    plan->header->vectorized = true;
    anvil_func_invalidate_cfg(plan->func);
    result = ANVIL_PASS_RUN_CHANGED;

done:
    free(setup);
    free(bodies);
    free(tail);
    return result;
}

static bool vectorize_at(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_def_use_t *uses, size_t loop,
                         void *state, bool *failed)
{
    (void)uses;
    (void)state;
    anvil_pass_result_t status = index_pointer_search(func, cfg, loops, loop);
    if (status != ANVIL_PASS_RUN_UNCHANGED) {
        *failed = status == ANVIL_PASS_RUN_ERROR;
        return status == ANVIL_PASS_RUN_CHANGED;
    }
    lv_plan *plan = calloc(1, sizeof(*plan));
    if (!plan) {
        *failed = true;
        return false;
    }
    plan->func = func;
    plan->ctx = func->owner_ctx;
    bool matched = match_loop(plan, cfg, loops, loop);
    if (!matched) {
        /* An open search, from a fresh plan. */
        memset(plan, 0, sizeof(*plan));
        plan->func = func;
        plan->ctx = func->owner_ctx;
        matched = match_open_loop(plan, cfg, loops, loop);
    }
    anvil_instr_t *selects[LV_BODY_LIMIT];
    size_t num_selects = 0;
    if (matched && !masks_as_selects(plan, selects, &num_selects))
        status = ANVIL_PASS_RUN_ERROR;
    else if (matched && classify_body(plan) && match_reductions(plan) && plan->num_streams)
        status = choose_width(plan);
    if (matched && status == ANVIL_PASS_RUN_UNCHANGED)
        status = choose_mixed(plan);
    if (status == ANVIL_PASS_RUN_CHANGED) {
        plan->interleave = plan->open || plan->mixed ? 1 : interleave(plan);
        vector_total(plan, false, &plan->remainder, &plan->remainder_bytes);
        status = !profitable(plan) ? ANVIL_PASS_RUN_UNCHANGED : plan->open ? vectorize_open(plan) : vectorize_loop(plan);
    }
    if (status != ANVIL_PASS_RUN_CHANGED)
        selects_as_masks(selects, num_selects);
    free(plan);
    *failed = status == ANVIL_PASS_RUN_ERROR;
    return status == ANVIL_PASS_RUN_CHANGED;
}

static anvil_pass_result_t loop_vectorize(anvil_func_t *func)
{
    if (!func || !func->parent || !func->owner_ctx)
        return ANVIL_PASS_RUN_ERROR;
    const anvil_backend_t *backend = func->owner_ctx->backend;
    if (!backend || !backend->ops || !backend->ops->vector_operation_cost)
        return ANVIL_PASS_RUN_UNCHANGED;

    /* A vectorized loop's header is marked, and an indexed search is matched
     * by the next round; a scalar loop left for a narrower epilogue is
     * offered again with fewer trips (remainder_trips). */
    return anvil_opt_rewrite_loops(func, false, vectorize_at, NULL);
}

/* The pass, then the vector loops' verdicts it left for epilogues
 * forgotten: they name values later passes may change. */
anvil_pass_result_t anvil_pass_loop_vectorize(anvil_func_t *func)
{
    anvil_pass_result_t result = loop_vectorize(func);
    for (anvil_block_t *block = func ? func->blocks : NULL; block; block = block->next)
        block->remainder_checked = NULL;
    return result;
}
