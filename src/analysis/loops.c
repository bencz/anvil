#include "anvil/anvil_analysis.h"

#include <stdlib.h>
#include <string.h>

bool anvil_loop_contains(const anvil_loop_analysis_t *analysis, size_t loop, size_t block)
{
    if (!analysis || loop >= analysis->count || block >= analysis->block_count)
        return false;

    return (analysis->members[loop * analysis->words + block / 64] & (UINT64_C(1) << (block % 64))) != 0;
}

static void add_member(anvil_loop_analysis_t *analysis, size_t loop, size_t block)
{
    analysis->members[loop * analysis->words + block / 64] |= UINT64_C(1) << (block % 64);
    analysis->loops[loop].member_count++;
}

void anvil_loop_analysis_destroy(anvil_loop_analysis_t *analysis)
{
    if (!analysis)
        return;

    free(analysis->loops);
    free(analysis->members);
    free(analysis->innermost);
    free(analysis->loop_of_header);
    memset(analysis, 0, sizeof(*analysis));
}

static bool has_latch(const anvil_graph_t *cfg, size_t header)
{
    for (size_t edge = cfg->predecessor_offsets[header]; edge < cfg->predecessor_offsets[header + 1]; edge++)
    {
        if (anvil_graph_dominates(cfg, header, cfg->predecessors[edge]))
            return true;
    }

    return false;
}

static void collect_members(const anvil_graph_t *cfg, anvil_loop_analysis_t *analysis, size_t loop, size_t *worklist)
{
    anvil_loop_info_t *info = &analysis->loops[loop];
    size_t count = 0;
    add_member(analysis, loop, info->header);
    for (size_t edge = cfg->predecessor_offsets[info->header]; edge < cfg->predecessor_offsets[info->header + 1]; edge++)
    {
        size_t latch = cfg->predecessors[edge];
        if (!anvil_graph_dominates(cfg, info->header, latch))
            continue;

        info->latch_count++;
        if (!anvil_loop_contains(analysis, loop, latch))
        {
            add_member(analysis, loop, latch);
            worklist[count++] = latch;
        }
    }

    while (count)
    {
        size_t block = worklist[--count];
        for (size_t edge = cfg->predecessor_offsets[block]; edge < cfg->predecessor_offsets[block + 1]; edge++)
        {
            size_t predecessor = cfg->predecessors[edge];
            if (cfg->rank[predecessor] != SIZE_MAX && !anvil_loop_contains(analysis, loop, predecessor))
            {
                add_member(analysis, loop, predecessor);
                worklist[count++] = predecessor;
            }
        }
    }

    size_t outside_count = 0;
    for (size_t edge = cfg->predecessor_offsets[info->header]; edge < cfg->predecessor_offsets[info->header + 1]; edge++)
    {
        size_t predecessor = cfg->predecessors[edge];
        if (!anvil_loop_contains(analysis, loop, predecessor))
        {
            outside_count++;
            info->preheader = predecessor;
        }
    }
    if (outside_count != 1 || cfg->successor_offsets[info->preheader + 1] - cfg->successor_offsets[info->preheader] != 1)
        info->preheader = SIZE_MAX;

    for (size_t block = 0; block < cfg->count; block++)
    {
        if (!anvil_loop_contains(analysis, loop, block))
            continue;

        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
        {
            if (!anvil_loop_contains(analysis, loop, cfg->successors[edge]))
                info->exit_edge_count++;
        }
    }
}

bool anvil_graph_loop_analysis(anvil_ctx_t *ctx, const anvil_graph_t *cfg, anvil_loop_analysis_t *analysis)
{
    if (!cfg || !analysis || !cfg->count || cfg->entry >= cfg->count || cfg->count > SIZE_MAX - 63)
        return false;

    memset(analysis, 0, sizeof(*analysis));
    for (size_t rank = 0; rank < cfg->reachable_count; rank++)
    {
        if (has_latch(cfg, cfg->rpo[rank]))
            analysis->count++;
    }

    analysis->block_count = cfg->count;
    analysis->words = (cfg->count + 63) / 64;
    analysis->innermost = anvil_ctx_calloc(ctx, cfg->count, sizeof(*analysis->innermost));
    analysis->loop_of_header = anvil_ctx_calloc(ctx, cfg->count, sizeof(*analysis->loop_of_header));
    if (!analysis->innermost || !analysis->loop_of_header)
        goto fail;

    for (size_t block = 0; block < cfg->count; block++)
    {
        analysis->innermost[block] = SIZE_MAX;
        analysis->loop_of_header[block] = SIZE_MAX;
    }
    if (!analysis->count)
        return true;

    if (analysis->count > SIZE_MAX / analysis->words)
        goto fail;

    analysis->loops = anvil_ctx_calloc(ctx, analysis->count, sizeof(*analysis->loops));
    analysis->members = anvil_ctx_calloc(ctx, analysis->count * analysis->words, sizeof(*analysis->members));
    size_t *worklist = anvil_ctx_calloc(ctx, cfg->count, sizeof(*worklist));
    if (!analysis->loops || !analysis->members || !worklist)
    {
        free(worklist);
        goto fail;
    }

    size_t loop = 0;
    for (size_t rank = 0; rank < cfg->reachable_count; rank++)
    {
        size_t header = cfg->rpo[rank];
        if (!has_latch(cfg, header))
            continue;

        analysis->loops[loop].header = header;
        analysis->loops[loop].preheader = SIZE_MAX;
        analysis->loops[loop].parent = SIZE_MAX;
        collect_members(cfg, analysis, loop++, worklist);
    }
    free(worklist);

    for (loop = 0; loop < analysis->count; loop++)
    {
        anvil_loop_info_t *info = &analysis->loops[loop];
        size_t parent_size = SIZE_MAX;
        for (size_t candidate = 0; candidate < analysis->count; candidate++)
        {
            const anvil_loop_info_t *parent = &analysis->loops[candidate];
            if (parent->member_count > info->member_count && parent->member_count < parent_size && anvil_loop_contains(analysis, candidate, info->header))
            {
                info->parent = candidate;
                parent_size = parent->member_count;
            }
        }
    }

    for (loop = 0; loop < analysis->count; loop++)
    {
        size_t parent = loop;
        while (parent != SIZE_MAX)
        {
            analysis->loops[loop].depth++;
            parent = analysis->loops[parent].parent;
        }
    }

    /* Loops come outer first (their headers in reverse postorder): a later
     * one containing a block is nested in the earlier ones. */
    for (loop = 0; loop < analysis->count; loop++)
    {
        analysis->loop_of_header[analysis->loops[loop].header] = loop;
        const uint64_t *members = &analysis->members[loop * analysis->words];
        for (size_t word = 0; word < analysis->words; word++)
        {
            for (size_t bit = 0; bit < 64 && members[word] >> bit; bit++)
            {
                if (members[word] >> bit & 1)
                    analysis->innermost[word * 64 + bit] = loop;
            }
        }
    }

    return true;

fail:
    anvil_loop_analysis_destroy(analysis);
    return false;
}

typedef struct {
    const anvil_opt_cfg_t *cfg;
    const anvil_loop_analysis_t *loops;
    bool *placed;
    bool *deferred;            /* cold, or dominated by a cold block */
    size_t *order;
    size_t count;
} layout_state_t;

/* Places, in reverse postorder, the unplaced blocks of `loop` (every block
 * for SIZE_MAX); reaching the header of a nested loop places that whole
 * loop first.  Deferred blocks follow the rest of their innermost loop
 * (off the fall-through path, but within the loop's extent, so the values
 * they use do not stay live to the end of the function); those in no loop
 * wait for the end of the function. */
static void place_region(layout_state_t *state, size_t loop)
{
    const anvil_opt_cfg_t *cfg = state->cfg;
    for (size_t rank = 0; rank < cfg->reachable_count; rank++)
    {
        size_t block = cfg->rpo[rank];
        if (state->placed[block] || state->deferred[block] || (loop != SIZE_MAX && !anvil_loop_contains(state->loops, loop, block)))
            continue;
        size_t nested = state->loops->loop_of_header[block];
        if (nested != SIZE_MAX && nested != loop)
        {
            place_region(state, nested);
            continue;
        }
        state->placed[block] = true;
        state->order[state->count++] = block;
    }
    for (size_t rank = 0; loop != SIZE_MAX && rank < cfg->reachable_count; rank++)
    {
        size_t block = cfg->rpo[rank];
        if (state->deferred[block] && !state->placed[block] && state->loops->innermost[block] == loop)
        {
            state->placed[block] = true;
            state->order[state->count++] = block;
        }
    }
}

bool anvil_opt_cfg_loop_layout(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const bool *cold, size_t *order)
{
    if (!cfg || !order || !cfg->count)
        return false;

    anvil_loop_analysis_t built = {0};
    if (!loops && !anvil_loop_analysis_build(cfg, &built))
        return false;
    anvil_ctx_t *ctx = cfg->blocks[cfg->entry]->parent->owner_ctx;
    layout_state_t state = {
        .cfg = cfg,
        .loops = loops ? loops : &built,
        .placed = anvil_ctx_calloc(ctx, cfg->count, sizeof(*state.placed)),
        .deferred = anvil_ctx_calloc(ctx, cfg->count, sizeof(*state.deferred)),
        .order = order,
    };
    bool *own_cold = cold ? NULL : anvil_ctx_calloc(ctx, cfg->count, sizeof(*own_cold));
    bool ok = state.placed && state.deferred && (cold || own_cold);
    if (ok)
    {
        if (own_cold)
            anvil_branch_cold_blocks(cfg, own_cold);
        if (!cold)
            cold = own_cold;
        /* RPO visits a block's immediate dominator first. */
        for (size_t rank = 0; rank < cfg->reachable_count; rank++)
        {
            size_t block = cfg->rpo[rank], idom = cfg->idom[block];
            state.deferred[block] = block != cfg->entry && (cold[block] || (idom != SIZE_MAX && idom != block && state.deferred[idom]));
        }
        place_region(&state, SIZE_MAX);
        /* Cold code outside loops, in reverse postorder (its dominators
         * placed first). */
        for (size_t rank = 0; rank < cfg->reachable_count; rank++)
        {
            size_t block = cfg->rpo[rank];
            if (state.deferred[block] && !state.placed[block])
                order[state.count++] = block;
        }
        /* Unreachable blocks keep their place after the reachable ones. */
        for (size_t rank = cfg->reachable_count; rank < cfg->count; rank++)
            order[state.count++] = cfg->rpo[rank];
    }
    free(own_cold);
    free(state.placed);
    free(state.deferred);
    if (!loops)
        anvil_loop_analysis_destroy(&built);
    return ok;
}

bool anvil_opt_cfg_build_layout(anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const bool *cold)
{
    if (!cfg || !cfg->count)
        return false;
    free(cfg->layout);
    cfg->layout = anvil_ctx_calloc(cfg->blocks[cfg->entry]->parent->owner_ctx, cfg->count, sizeof(*cfg->layout));
    return cfg->layout && anvil_opt_cfg_loop_layout(cfg, loops, cold, cfg->layout);
}
