#include "anvil/anvil_analysis.h"

#include <stdlib.h>
#include <string.h>

/* Static weights where the front end gave none: the ratios of Ball and
 * Larus, "Branch Prediction for Free" (PLDI 1993), as LLVM's branch
 * probability analysis uses them.  A loop's back edge or the edge staying
 * in the loop against the one leaving it, 124 to 4; a compare the
 * heuristics expect true against false, 20 to 12. */
enum {
    LOOP_STAY_WEIGHT = 124,
    LOOP_EXIT_WEIGHT = 4,
    EXPECTED_WEIGHT = 20,
    UNEXPECTED_WEIGHT = 12,
};

/* Masses within one region: its entry is MASS_ONE. */
enum { MASS_BITS = 24 };
#define MASS_ONE (UINT64_C(1) << MASS_BITS)

static bool calls_cold(const anvil_block_t *block)
{
    for (const anvil_instr_t *instr = block->first; instr; instr = instr->next) {
        const anvil_func_t *callee = anvil_instr_direct_callee(instr);
        if (callee && (callee->cold || callee->noreturn))
            return true;
    }
    return false;
}

void anvil_branch_cold_blocks(const anvil_opt_cfg_t *cfg, bool *cold)
{
    for (size_t block = 0; block < cfg->count; block++)
        cold[block] = cfg->blocks[block]->cold || calls_cold(cfg->blocks[block]);
    /* Postorder first: a block's successors settle before it, but for the
     * back edges, which another round follows. */
    bool changed = true;
    while (changed) {
        changed = false;
        for (size_t rank = cfg->reachable_count; rank-- > 0;) {
            size_t block = cfg->rpo[rank];
            size_t first = cfg->successor_offsets[block], end = cfg->successor_offsets[block + 1];
            if (cold[block] || first == end)
                continue;
            bool all = true;
            for (size_t edge = first; edge < end && all; edge++)
                all = cold[cfg->successors[edge]];
            if (all) {
                cold[block] = true;
                changed = true;
            }
        }
    }
}

/* The boolean `value` holds widened (`value` itself when an i1, else the
 * i1 a zext or sext widens), or NULL. */
static const anvil_value_t *widened_boolean(const anvil_value_t *value)
{
    if (value->type && value->type->kind == ANVIL_TYPE_I1)
        return value;
    const anvil_instr_t *widen = value->kind == ANVIL_VAL_INSTR ? value->data.instr : NULL;
    if (!widen || (widen->op != ANVIL_OP_ZEXT && widen->op != ANVIL_OP_SEXT) || widen->num_operands != 1)
        return NULL;
    const anvil_value_t *flag = widen->operands[0];
    return flag->type && flag->type->kind == ANVIL_TYPE_I1 ? flag : NULL;
}

/* +1 when the heuristics expect the compare `condition` to be true, -1
 * false, 0 when they say nothing: pointers are rarely equal (one is often
 * null), an integer rarely equals a given constant or is negative, floating
 * values are rarely equal and rarely NaN (`*rare` then: unordered is as
 * unlikely as a cold path; a value compared with itself is equal unless it
 * is a NaN).  A boolean, widened or not, tested against zero is its own
 * compare (negated for == 0), not an integer that rarely equals one. */
static int expected_outcome(const anvil_value_t *condition, bool *rare)
{
    *rare = false;
    if (!condition || condition->kind != ANVIL_VAL_INSTR || !condition->data.instr || condition->data.instr->num_operands != 2)
        return 0;
    const anvil_instr_t *compare = condition->data.instr;
    const anvil_value_t *left = compare->operands[0], *right = compare->operands[1];
    if (compare->op == ANVIL_OP_FCMP) {
        bool itself = left == right;
        switch (compare->fcmp_pred) {
        case ANVIL_FCMP_OEQ:
        case ANVIL_FCMP_UEQ:
            *rare = itself;
            return itself ? 1 : -1;
        case ANVIL_FCMP_ONE:
        case ANVIL_FCMP_UNE:
            *rare = itself;
            return itself ? -1 : 1;
        case ANVIL_FCMP_UNO:
            *rare = true;
            return -1;
        case ANVIL_FCMP_ORD:
            *rare = true;
            return 1;
        default:
            return 0;
        }
    }
    anvil_op_t op = compare->op;
    bool zero_right = right->kind == ANVIL_VAL_CONST_INT && right->data.i == 0;
    bool zero_left = left->kind == ANVIL_VAL_CONST_INT && left->data.i == 0;
    const anvil_value_t *flag = (op == ANVIL_OP_CMP_EQ || op == ANVIL_OP_CMP_NE) && zero_left != zero_right ? widened_boolean(zero_right ? left : right)
                                                                                                         : NULL;
    if (flag) {
        int outcome = expected_outcome(flag, rare);
        return op == ANVIL_OP_CMP_NE ? outcome : -outcome;
    }
    if (op == ANVIL_OP_CMP_EQ || op == ANVIL_OP_CMP_NE) {
        bool pointers = left->type && left->type->kind == ANVIL_TYPE_PTR;
        bool constant = left->kind == ANVIL_VAL_CONST_INT || right->kind == ANVIL_VAL_CONST_INT || left->kind == ANVIL_VAL_CONST_NULL ||
                        right->kind == ANVIL_VAL_CONST_NULL;
        if (!pointers && !constant)
            return 0;
        return op == ANVIL_OP_CMP_EQ ? -1 : 1;
    }
    /* A signed order against zero, the zero on either side. */
    if (zero_left == zero_right)
        return 0;
    switch (op) {
    case ANVIL_OP_CMP_LT:
    case ANVIL_OP_CMP_LE:
        return zero_right ? -1 : 1;
    case ANVIL_OP_CMP_GT:
    case ANVIL_OP_CMP_GE:
        return zero_right ? 1 : -1;
    default:
        return 0;
    }
}

/* The heuristic weights of `block`'s terminator successors (count of
 * them) into `weights`. */
static void static_weights(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const bool *cold, size_t block, uint64_t *weights,
                           size_t count)
{
    const anvil_instr_t *terminator = cfg->blocks[block]->last;
    const size_t *targets = &cfg->source_targets[cfg->source_offsets[block]];
    size_t num_cold = 0;
    for (size_t i = 0; i < count; i++)
        num_cold += cold[targets[i]];
    if (num_cold && num_cold < count && !cold[block]) {
        for (size_t i = 0; i < count; i++)
            weights[i] = cold[targets[i]] ? 1 : ANVIL_BRANCH_HINT_WEIGHT;
        return;
    }
    for (size_t i = 0; i < count; i++)
        weights[i] = 1;
    if (terminator->op != ANVIL_OP_BR_COND || count != 2 || targets[0] == targets[1])
        return;
    /* Staying in the innermost loop against leaving it (a back edge stays). */
    size_t loop = loops->innermost[block];
    if (loop != SIZE_MAX) {
        bool stays[2];
        for (size_t i = 0; i < 2; i++)
            stays[i] = anvil_loop_contains(loops, loop, targets[i]);
        if (stays[0] != stays[1]) {
            weights[0] = stays[0] ? LOOP_STAY_WEIGHT : LOOP_EXIT_WEIGHT;
            weights[1] = stays[1] ? LOOP_STAY_WEIGHT : LOOP_EXIT_WEIGHT;
            return;
        }
    }
    bool rare;
    int expected = expected_outcome(terminator->num_operands ? terminator->operands[0] : NULL, &rare);
    if (!expected)
        return;
    uint64_t likely = rare ? ANVIL_BRANCH_HINT_WEIGHT : EXPECTED_WEIGHT, unlikely = rare ? 1 : UNEXPECTED_WEIGHT;
    weights[0] = expected > 0 ? likely : unlikely;
    weights[1] = expected > 0 ? unlikely : likely;
}

uint32_t anvil_probability_ratio(uint64_t part, uint64_t whole)
{
    if (!whole)
        return 0;
    if (part > whole)
        part = whole;
    while (part > (UINT64_MAX >> ANVIL_PROB_BITS)) {
        part >>= 1;
        whole >>= 1;
    }
    uint64_t share = (part << ANVIL_PROB_BITS) / whole;
    return share ? (uint32_t)share : 1;
}

/* Probabilities from weights: each its share of ANVIL_PROB_ONE, none 0
 * (a frequency of 0 would hide the block), the rounding given to or taken
 * from the heaviest.  Minimum shares of many light successors can sum past
 * ANVIL_PROB_ONE by more than the heaviest holds: it then keeps 1. */
static void normalize(const uint64_t *weights, size_t count, uint32_t *probability)
{
    uint64_t sum = 0;
    size_t heaviest = 0;
    for (size_t i = 0; i < count; i++) {
        sum += weights[i];
        if (weights[i] > weights[heaviest])
            heaviest = i;
    }
    uint64_t given = 0;
    for (size_t i = 0; i < count; i++) {
        probability[i] = sum ? anvil_probability_ratio(weights[i], sum) : (uint32_t)(ANVIL_PROB_ONE / count);
        given += probability[i];
    }
    if (given < ANVIL_PROB_ONE)
        probability[heaviest] += (uint32_t)(ANVIL_PROB_ONE - given);
    else if (given > ANVIL_PROB_ONE)
        probability[heaviest] = probability[heaviest] > given - ANVIL_PROB_ONE ? probability[heaviest] - (uint32_t)(given - ANVIL_PROB_ONE) : 1;
}

void anvil_branch_profile_destroy(anvil_branch_profile_t *profile)
{
    if (!profile)
        return;
    free(profile->source);
    free(profile->cold);
    memset(profile, 0, sizeof(*profile));
}

bool anvil_branch_profile_build(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, anvil_branch_profile_t *profile)
{
    memset(profile, 0, sizeof(*profile));
    if (!cfg || !loops || !cfg->count)
        return false;
    anvil_ctx_t *ctx = cfg->blocks[cfg->entry]->parent->owner_ctx;
    size_t sources = cfg->source_offsets[cfg->count], widest = 1;
    for (size_t block = 0; block < cfg->count; block++)
        if (cfg->source_offsets[block + 1] - cfg->source_offsets[block] > widest)
            widest = cfg->source_offsets[block + 1] - cfg->source_offsets[block];
    profile->source = anvil_ctx_calloc(ctx, sources ? sources : 1, sizeof(*profile->source));
    profile->cold = anvil_ctx_calloc(ctx, cfg->count, sizeof(*profile->cold));
    uint64_t *weights = anvil_ctx_calloc(ctx, widest, sizeof(*weights));
    bool ok = profile->source && profile->cold && weights;
    if (ok)
        anvil_branch_cold_blocks(cfg, profile->cold);
    for (size_t block = 0; ok && block < cfg->count; block++) {
        size_t first = cfg->source_offsets[block], count = cfg->source_offsets[block + 1] - first;
        if (!count)
            continue;
        const uint32_t *given = anvil_branch_weights(cfg->blocks[block]->last);
        if (given) {
            for (size_t i = 0; i < count; i++)
                weights[i] = given[i];
        } else {
            static_weights(cfg, loops, profile->cold, block, weights, count);
        }
        normalize(weights, count, &profile->source[first]);
    }
    free(weights);
    if (!ok)
        anvil_branch_profile_destroy(profile);
    return ok;
}

bool anvil_branch_profile_frequencies(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_branch_profile_t *profile,
                                      uint64_t *frequency)
{
    if (!cfg || !loops || !profile || !profile->source || !frequency || !cfg->count)
        return false;
    anvil_ctx_t *ctx = cfg->blocks[cfg->entry]->parent->owner_ctx;
    size_t edges = cfg->successor_offsets[cfg->count];
    uint32_t *edge = anvil_ctx_calloc(ctx, edges ? edges : 1, sizeof(*edge));
    size_t *slot = anvil_ctx_calloc(ctx, cfg->count, sizeof(*slot));
    bool ok = edge && slot;
    for (size_t block = 0; ok && block < cfg->count; block++) {
        /* Parallel successors (switch cases sharing a block) add up on
         * their one CFG edge. */
        for (size_t at = cfg->successor_offsets[block]; at < cfg->successor_offsets[block + 1]; at++)
            slot[cfg->successors[at]] = at;
        for (size_t i = cfg->source_offsets[block]; i < cfg->source_offsets[block + 1]; i++)
            edge[slot[cfg->source_targets[i]]] += profile->source[i];
    }
    anvil_graph_t graph = anvil_opt_cfg_graph(cfg);
    ok = ok && anvil_graph_block_frequencies(ctx, &graph, loops, edge, frequency);
    free(edge);
    free(slot);
    return ok;
}

uint32_t anvil_branch_profile_successor(const anvil_opt_cfg_t *cfg, const anvil_branch_profile_t *profile, size_t block, size_t successor)
{
    if (!cfg || !profile || !profile->source || block >= cfg->count || successor >= cfg->source_offsets[block + 1] - cfg->source_offsets[block])
        return 0;
    return profile->source[cfg->source_offsets[block] + successor];
}

/* What a region (a loop, or the function outside every loop) passes to
 * where it exits: the mass leaving towards `target` per entry. */
typedef struct {
    size_t target;
    uint64_t mass;
} region_exit_t;

typedef struct {
    region_exit_t *items;
    size_t count, capacity;
} region_exits_t;

typedef struct {
    anvil_ctx_t *ctx;
    const anvil_graph_t *graph;
    const anvil_loop_analysis_t *loops;
    const uint32_t *probability;
    size_t top;                 /* the region index of the function itself */
    size_t *node_offsets;       /* per region, its nodes in reverse postorder */
    size_t *nodes;
    uint64_t *mass;             /* per block, within the region being walked */
    uint64_t *local;            /* per block, per entry of its innermost region */
    uint64_t *entry_mass;       /* per loop, in its parent region */
    uint64_t *entries;          /* per loop, per entry of its parent region */
    region_exits_t *exits;      /* per region */
    uint64_t cyclic;
    bool failed;
} frequency_state_t;

static size_t region_of(const frequency_state_t *state, size_t loop)
{
    return loop == SIZE_MAX ? state->top : loop;
}

static void add_exit(frequency_state_t *state, size_t region, size_t target, uint64_t mass)
{
    region_exits_t *exits = &state->exits[region];
    for (size_t i = 0; i < exits->count; i++) {
        if (exits->items[i].target == target) {
            exits->items[i].mass += mass;
            return;
        }
    }
    if (exits->count == exits->capacity) {
        size_t capacity = exits->capacity ? exits->capacity * 2 : 4;
        region_exit_t *grown = anvil_ctx_realloc(state->ctx, exits->items, capacity * sizeof(*grown));
        if (!grown) {
            state->failed = true;
            return;
        }
        exits->items = grown;
        exits->capacity = capacity;
    }
    exits->items[exits->count++] = (region_exit_t){target, mass};
}

static void flow(frequency_state_t *state, size_t region, size_t target, uint64_t mass)
{
    if (!mass)
        return;
    if (region != state->top && target == state->loops->loops[region].header)
        state->cyclic += mass;
    else if (region == state->top || anvil_loop_contains(state->loops, region, target))
        state->mass[target] += mass;
    else
        add_exit(state, region, target, mass);
}

/* The loop `node` heads when it is a nested loop's header standing for
 * that loop in `region`, else SIZE_MAX. */
static size_t nested_loop(const frequency_state_t *state, size_t region, size_t node)
{
    size_t loop = state->loops->loop_of_header[node];
    return loop != SIZE_MAX && loop != region ? loop : SIZE_MAX;
}

static uint64_t per_entry(uint64_t mass, uint64_t remaining)
{
    return mass * MASS_ONE / remaining;
}

static void walk_region(frequency_state_t *state, size_t region)
{
    const anvil_graph_t *graph = state->graph;
    size_t first = state->node_offsets[region], end = state->node_offsets[region + 1];
    for (size_t at = first; at < end; at++)
        state->mass[state->nodes[at]] = 0;
    state->mass[region == state->top ? graph->entry : state->loops->loops[region].header] = MASS_ONE;
    state->cyclic = 0;
    for (size_t at = first; at < end && !state->failed; at++) {
        size_t node = state->nodes[at], loop = nested_loop(state, region, node);
        uint64_t mass = state->mass[node];
        if (loop != SIZE_MAX) {
            state->entry_mass[loop] = mass;
            const region_exits_t *exits = &state->exits[loop];
            for (size_t i = 0; i < exits->count; i++)
                flow(state, region, exits->items[i].target, (mass * exits->items[i].mass) >> MASS_BITS);
            continue;
        }
        for (size_t edge = graph->successor_offsets[node]; edge < graph->successor_offsets[node + 1]; edge++)
            flow(state, region, graph->successors[edge], (mass * state->probability[edge]) >> ANVIL_PROB_BITS);
    }
    /* The header runs once per entry plus once per return along a back
     * edge: 1 / (1 - cyclic) times, at most ANVIL_LOOP_SCALE_MAX. */
    uint64_t returning = state->cyclic < MASS_ONE ? state->cyclic : MASS_ONE;
    uint64_t remaining = region == state->top ? MASS_ONE : MASS_ONE - returning;
    if (remaining < MASS_ONE / ANVIL_LOOP_SCALE_MAX)
        remaining = MASS_ONE / ANVIL_LOOP_SCALE_MAX;
    for (size_t at = first; at < end; at++) {
        size_t node = state->nodes[at], loop = nested_loop(state, region, node);
        if (loop != SIZE_MAX)
            state->entries[loop] = per_entry(state->entry_mass[loop], remaining);
        else
            state->local[node] = per_entry(state->mass[node], remaining);
    }
    region_exits_t *exits = &state->exits[region];
    for (size_t i = 0; i < exits->count; i++)
        exits->items[i].mass = per_entry(exits->items[i].mass, remaining);
}

uint64_t anvil_frequency_scale(uint64_t value, uint64_t factor, unsigned bits)
{
    uint64_t high = value >> bits, low = value & ((UINT64_C(1) << bits) - 1);
    if (factor && high > UINT64_MAX / factor)
        return UINT64_MAX;
    uint64_t result = high * factor, rest = (low * factor) >> bits;
    return result > UINT64_MAX - rest ? UINT64_MAX : result + rest;
}

bool anvil_graph_block_frequencies(anvil_ctx_t *ctx, const anvil_graph_t *graph, const anvil_loop_analysis_t *loops, const uint32_t *probability,
                                   uint64_t *frequency)
{
    if (!graph || !loops || !probability || !frequency || !graph->count)
        return false;
    size_t regions = loops->count + 1;
    frequency_state_t state = {
        .ctx = ctx,
        .graph = graph,
        .loops = loops,
        .probability = probability,
        .top = loops->count,
        .node_offsets = anvil_ctx_calloc(ctx, regions + 1, sizeof(size_t)),
        .nodes = anvil_ctx_calloc(ctx, 2 * graph->count, sizeof(size_t)),
        .mass = anvil_ctx_calloc(ctx, graph->count, sizeof(uint64_t)),
        .local = anvil_ctx_calloc(ctx, graph->count, sizeof(uint64_t)),
        .entry_mass = anvil_ctx_calloc(ctx, regions, sizeof(uint64_t)),
        .entries = anvil_ctx_calloc(ctx, regions, sizeof(uint64_t)),
        .exits = anvil_ctx_calloc(ctx, regions, sizeof(region_exits_t)),
    };
    bool ok = state.node_offsets && state.nodes && state.mass && state.local && state.entry_mass && state.entries && state.exits;
    if (ok) {
        /* Each block is a node of its innermost region; a loop's header
         * also stands for the whole loop in its parent region. */
        for (size_t rank = 0; rank < graph->reachable_count; rank++) {
            size_t block = graph->rpo[rank], loop = loops->innermost[block];
            state.node_offsets[region_of(&state, loop) + 1]++;
            if (loops->loop_of_header[block] != SIZE_MAX)
                state.node_offsets[region_of(&state, loops->loops[loops->loop_of_header[block]].parent) + 1]++;
        }
        for (size_t region = 0; region < regions; region++)
            state.node_offsets[region + 1] += state.node_offsets[region];
        size_t *cursor = anvil_ctx_calloc(ctx, regions, sizeof(size_t));
        ok = cursor != NULL;
        for (size_t region = 0; ok && region < regions; region++)
            cursor[region] = state.node_offsets[region];
        for (size_t rank = 0; ok && rank < graph->reachable_count; rank++) {
            size_t block = graph->rpo[rank];
            state.nodes[cursor[region_of(&state, loops->innermost[block])]++] = block;
            if (loops->loop_of_header[block] != SIZE_MAX)
                state.nodes[cursor[region_of(&state, loops->loops[loops->loop_of_header[block]].parent)]++] = block;
        }
        free(cursor);
    }
    /* Innermost loops first: a loop's exits are known when its parent
     * region walks past its header. */
    for (size_t loop = loops->count; ok && loop-- > 0;)
        walk_region(&state, loop);
    if (ok)
        walk_region(&state, state.top);
    ok = ok && !state.failed;
    if (ok) {
        /* Outer loops first (their headers come first in reverse
         * postorder): runs per function entry, down the nest. */
        uint64_t *runs = state.entry_mass;
        for (size_t loop = 0; loop < loops->count; loop++) {
            size_t parent = loops->loops[loop].parent;
            runs[loop] = anvil_frequency_scale(parent == SIZE_MAX ? ANVIL_FREQ_ENTRY : runs[parent], state.entries[loop], MASS_BITS);
        }
        for (size_t block = 0; block < graph->count; block++)
            frequency[block] = 0;
        for (size_t rank = 0; rank < graph->reachable_count; rank++) {
            size_t block = graph->rpo[rank], loop = loops->innermost[block];
            uint64_t value = anvil_frequency_scale(loop == SIZE_MAX ? ANVIL_FREQ_ENTRY : runs[loop], state.local[block], MASS_BITS);
            frequency[block] = value ? value : 1;
        }
    }
    for (size_t region = 0; state.exits && region < regions; region++)
        free(state.exits[region].items);
    free(state.node_offsets);
    free(state.nodes);
    free(state.mass);
    free(state.local);
    free(state.entry_mass);
    free(state.entries);
    free(state.exits);
    return ok;
}
