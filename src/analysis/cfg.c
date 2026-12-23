#include "anvil/anvil_analysis.h"

#include <stdlib.h>
#include <string.h>

size_t anvil_opt_cfg_index(const anvil_opt_cfg_t *cfg, const anvil_block_t *block)
{
    if (!cfg || !block || !cfg->map_capacity)
        return SIZE_MAX;

    size_t slot = (size_t)anvil_hash_mix64((uintptr_t)block) & (cfg->map_capacity - 1);
    while (cfg->block_map[slot])
    {
        size_t index = cfg->block_map[slot] - 1;
        if (cfg->blocks[index] == block)
            return index;

        slot = (slot + 1) & (cfg->map_capacity - 1);
    }

    return SIZE_MAX;
}

void anvil_opt_cfg_destroy(anvil_opt_cfg_t *cfg)
{
    if (!cfg)
        return;

    free(cfg->layout);
    cfg->layout = NULL;
    if (cfg->references && --*cfg->references)
    {
        memset(cfg, 0, sizeof(*cfg));
        return;
    }

    free(cfg->blocks);
    free(cfg->successor_offsets);
    free(cfg->successors);
    free(cfg->predecessor_offsets);
    free(cfg->predecessors);
    free(cfg->rpo);
    free(cfg->rpo_rank);
    free(cfg->idom);
    free(cfg->block_map);
    free(cfg->source_offsets);
    free(cfg->source_targets);
    free(cfg->references);
    memset(cfg, 0, sizeof(*cfg));
}

static anvil_block_t *successor_at(const anvil_instr_t *terminator, size_t index)
{
    if (!index)
        return terminator->true_block;
    if (terminator->op == ANVIL_OP_BR_COND)
        return terminator->false_block;

    return terminator->switch_blocks[index - 1];
}

void anvil_func_invalidate_cfg(anvil_func_t *func)
{
    if (!func || !func->cfg_cache)
        return;

    anvil_opt_cfg_destroy(func->cfg_cache);
    free(func->cfg_cache);
    func->cfg_cache = NULL;
}

/* Compare exact edges in linear time instead of trusting a hash or requiring
 * every existing/custom pass to remember a mutation notification. */
static bool cache_matches(const anvil_func_t *func, const anvil_opt_cfg_t *cfg)
{
    if (!cfg || !cfg->count || func->entry != cfg->blocks[cfg->entry])
        return false;

    size_t index = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
    {
        if (index >= cfg->count || block != cfg->blocks[index] || !block->last || block->last->num_switch_cases == SIZE_MAX)
            return false;

        size_t count = anvil_terminator_successor_count(block->last);
        size_t first = cfg->source_offsets[index];
        if (count != cfg->source_offsets[index + 1] - first)
            return false;

        for (size_t edge = 0; edge < count; edge++)
        {
            if (successor_at(block->last, edge) != cfg->blocks[cfg->source_targets[first + edge]])
                return false;
        }

        index++;
    }

    return index == cfg->count;
}

/* Iterative DFS avoids exhausting the host stack on generated CFGs.
 * Successors are visited last to first, so in reverse postorder a branch's
 * first (true) successor comes right after it, as in source order. */
static size_t graph_rpo(size_t entry, const size_t *successor_offsets, const size_t *successors, size_t *rpo, size_t *rank, size_t *stack,
                        size_t *cursor)
{
    size_t depth = 1, reached = 0;
    stack[0] = entry;
    cursor[0] = successor_offsets[entry + 1];
    rank[entry] = 0;

    while (depth)
    {
        size_t block = stack[depth - 1];
        size_t edge = cursor[depth - 1];
        if (edge > successor_offsets[block])
        {
            cursor[depth - 1]--;
            size_t successor = successors[edge - 1];
            if (rank[successor] == SIZE_MAX)
            {
                rank[successor] = 0;
                stack[depth] = successor;
                cursor[depth] = successor_offsets[successor + 1];
                depth++;
            }
        }
        else
        {
            rpo[reached++] = block;
            depth--;
        }
    }

    for (size_t index = 0; index < reached / 2; index++)
    {
        size_t opposite = reached - 1 - index;
        size_t block = rpo[index];
        rpo[index] = rpo[opposite];
        rpo[opposite] = block;
    }

    for (size_t index = 0; index < reached; index++)
        rank[rpo[index]] = index;
    return reached;
}

static size_t intersect_dominators(const size_t *rank, const size_t *idom, size_t left, size_t right)
{
    while (left != right)
    {
        if (rank[left] > rank[right])
            left = idom[left];
        else
            right = idom[right];
    }

    return left;
}

/* Cooper, Harvey and Kennedy, "A Simple, Fast Dominance Algorithm":
 * immediate dominators refined in reverse postorder until they settle. */
size_t anvil_graph_dominators(size_t count, size_t entry, const size_t *successor_offsets, const size_t *successors,
                              const size_t *predecessor_offsets, const size_t *predecessors, size_t *rpo, size_t *rank, size_t *idom,
                              size_t *scratch)
{
    for (size_t block = 0; block < count; block++)
    {
        rank[block] = SIZE_MAX;
        idom[block] = SIZE_MAX;
    }

    size_t reached = graph_rpo(entry, successor_offsets, successors, rpo, rank, scratch, scratch + count);
    idom[entry] = entry;
    bool changed;
    do
    {
        changed = false;
        for (size_t at = 1; at < reached; at++)
        {
            size_t block = rpo[at];
            size_t parent = SIZE_MAX;
            for (size_t edge = predecessor_offsets[block]; edge < predecessor_offsets[block + 1]; edge++)
            {
                size_t predecessor = predecessors[edge];
                if (idom[predecessor] == SIZE_MAX)
                    continue;

                parent = parent == SIZE_MAX ? predecessor : intersect_dominators(rank, idom, parent, predecessor);
            }

            if (idom[block] != parent)
            {
                idom[block] = parent;
                changed = true;
            }
        }
    } while (changed);
    return reached;
}

bool anvil_graph_dominates(const anvil_graph_t *graph, size_t dominator, size_t block)
{
    if (!graph || dominator >= graph->count || block >= graph->count || graph->idom[block] == SIZE_MAX)
        return false;

    /* A dominator comes first in reverse postorder. */
    if (graph->rank[dominator] > graph->rank[block])
        return false;

    while (block != dominator && block != graph->idom[block])
        block = graph->idom[block];

    return block == dominator;
}

anvil_graph_t anvil_opt_cfg_graph(const anvil_opt_cfg_t *cfg)
{
    return (anvil_graph_t){cfg->count, cfg->entry, cfg->successor_offsets, cfg->successors, cfg->predecessor_offsets, cfg->predecessors,
                           cfg->rpo, cfg->reachable_count, cfg->rpo_rank, cfg->idom};
}

bool anvil_opt_cfg_dominates(const anvil_opt_cfg_t *cfg, size_t dominator, size_t block)
{
    if (!cfg)
        return false;

    anvil_graph_t graph = anvil_opt_cfg_graph(cfg);
    return anvil_graph_dominates(&graph, dominator, block);
}

bool anvil_opt_cfg_has_cycle(const anvil_opt_cfg_t *cfg)
{
    for (size_t rank = 0; rank < cfg->reachable_count; rank++) {
        size_t block = cfg->rpo[rank];
        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
            if (cfg->rpo_rank[cfg->successors[edge]] <= rank)
                return true;
    }
    return false;
}

void anvil_dominator_tree_destroy(anvil_dominator_tree_t *tree)
{
    if (!tree)
        return;
    free(tree->enter);
    free(tree->leave);
    memset(tree, 0, sizeof(*tree));
}

bool anvil_dominator_tree_build(const anvil_opt_cfg_t *cfg, anvil_dominator_tree_t *tree)
{
    if (!tree)
        return false;
    memset(tree, 0, sizeof(*tree));
    if (!cfg || !cfg->count || cfg->entry >= cfg->count)
        return false;
    size_t count = cfg->count;
    anvil_ctx_t *ctx = cfg->blocks[cfg->entry]->parent->owner_ctx;
    tree->count = count;
    tree->enter = anvil_ctx_calloc(ctx, count, sizeof(*tree->enter));
    tree->leave = anvil_ctx_calloc(ctx, count, sizeof(*tree->leave));
    size_t *offsets = anvil_ctx_calloc(ctx, count + 1, sizeof(*offsets));
    size_t *children = anvil_ctx_calloc(ctx, count, sizeof(*children));
    size_t *stack = anvil_ctx_calloc(ctx, count, sizeof(*stack));
    size_t *cursor = anvil_ctx_calloc(ctx, count, sizeof(*cursor));
    bool ok = tree->enter && tree->leave && offsets && children && stack && cursor;
    for (size_t block = 0; ok && block < count; block++)
    {
        tree->enter[block] = SIZE_MAX;
        tree->leave[block] = SIZE_MAX;
        if (block != cfg->entry && cfg->idom[block] != SIZE_MAX)
            offsets[cfg->idom[block] + 1]++;
    }
    for (size_t block = 0; ok && block < count; block++)
    {
        offsets[block + 1] += offsets[block];
        cursor[block] = offsets[block];
    }
    for (size_t rank = 0; ok && rank < cfg->reachable_count; rank++)
    {
        size_t block = cfg->rpo[rank];
        if (block != cfg->entry)
            children[cursor[cfg->idom[block]]++] = block;
    }
    for (size_t block = 0; ok && block < count; block++)
        cursor[block] = offsets[block];
    size_t depth = 0;
    size_t timer = 0;
    if (ok)
    {
        stack[depth++] = cfg->entry;
        tree->enter[cfg->entry] = timer++;
    }
    while (depth)
    {
        size_t block = stack[depth - 1];
        if (cursor[block] < offsets[block + 1])
        {
            size_t child = children[cursor[block]++];
            tree->enter[child] = timer++;
            stack[depth++] = child;
            continue;
        }
        tree->leave[block] = timer - 1;
        depth--;
    }
    free(offsets);
    free(children);
    free(stack);
    free(cursor);
    if (!ok)
        anvil_dominator_tree_destroy(tree);
    return ok;
}

bool anvil_dominator_tree_dominates(const anvil_dominator_tree_t *tree, size_t dominator, size_t block)
{
    return dominator < tree->count && block < tree->count && tree->enter[dominator] != SIZE_MAX && tree->enter[block] != SIZE_MAX &&
           tree->enter[dominator] <= tree->enter[block] && tree->leave[block] <= tree->leave[dominator];
}

bool anvil_loop_analysis_build(const anvil_opt_cfg_t *cfg, anvil_loop_analysis_t *analysis)
{
    if (!cfg || !cfg->count || cfg->entry >= cfg->count)
        return false;

    anvil_graph_t graph = anvil_opt_cfg_graph(cfg);
    return anvil_graph_loop_analysis(cfg->blocks[cfg->entry]->parent->owner_ctx, &graph, analysis);
}

bool anvil_opt_cfg_build(anvil_func_t *func, anvil_opt_cfg_t *cfg)
{
    if (!func || !func->parent || !cfg)
        return false;

    memset(cfg, 0, sizeof(*cfg));
    anvil_ctx_t *ctx = func->parent->ctx;
    if (cache_matches(func, func->cfg_cache))
    {
        if (*func->cfg_cache->references == SIZE_MAX)
            goto overflow;

        *cfg = *func->cfg_cache;
        (*cfg->references)++;
        return true;
    }

    anvil_func_invalidate_cfg(func);
    size_t edges = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
    {
        if (!block->last || cfg->count == SIZE_MAX || block->last->num_switch_cases == SIZE_MAX)
            goto invalid;

        size_t count = anvil_terminator_successor_count(block->last);
        if (count > SIZE_MAX - edges)
            goto overflow;

        edges += count;
        cfg->count++;
    }

    if (!cfg->count)
        goto invalid;
    if (cfg->count >= SIZE_MAX / (2 * sizeof(size_t)) || edges > SIZE_MAX / sizeof(size_t))
        goto overflow;

    cfg->map_capacity = 4;
    while (cfg->map_capacity / 2 < cfg->count)
    {
        if (cfg->map_capacity > SIZE_MAX / (2 * sizeof(size_t)))
            goto overflow;

        cfg->map_capacity *= 2;
    }

    cfg->blocks = anvil_ctx_calloc(ctx, cfg->count, sizeof(*cfg->blocks));
    cfg->block_map = anvil_ctx_calloc(ctx, cfg->map_capacity, sizeof(*cfg->block_map));
    cfg->successor_offsets = anvil_ctx_calloc(ctx, cfg->count + 1, sizeof(size_t));
    cfg->predecessor_offsets = anvil_ctx_calloc(ctx, cfg->count + 1, sizeof(size_t));
    cfg->successors = anvil_ctx_calloc(ctx, edges ? edges : 1, sizeof(size_t));
    cfg->predecessors = anvil_ctx_calloc(ctx, edges ? edges : 1, sizeof(size_t));
    cfg->rpo = anvil_ctx_calloc(ctx, cfg->count, sizeof(size_t));
    cfg->rpo_rank = anvil_ctx_calloc(ctx, cfg->count, sizeof(size_t));
    cfg->idom = anvil_ctx_calloc(ctx, cfg->count, sizeof(size_t));
    cfg->source_offsets = anvil_ctx_calloc(ctx, cfg->count + 1, sizeof(size_t));
    cfg->source_targets = anvil_ctx_calloc(ctx, edges ? edges : 1, sizeof(size_t));
    if (!cfg->blocks || !cfg->block_map || !cfg->successor_offsets || !cfg->predecessor_offsets ||
        !cfg->successors || !cfg->predecessors || !cfg->rpo || !cfg->rpo_rank || !cfg->idom || !cfg->source_offsets || !cfg->source_targets)
        goto fail;

    size_t index = 0;
    for (anvil_block_t *block = func->blocks; block; block = block->next)
    {
        cfg->blocks[index] = block;
        cfg->rpo_rank[index] = SIZE_MAX;
        cfg->idom[index] = SIZE_MAX;
        size_t slot = (size_t)anvil_hash_mix64((uintptr_t)block) & (cfg->map_capacity - 1);
        while (cfg->block_map[slot])
            slot = (slot + 1) & (cfg->map_capacity - 1);

        cfg->block_map[slot] = ++index;
    }

    cfg->entry = anvil_opt_cfg_index(cfg, func->entry);
    if (cfg->entry == SIZE_MAX)
        goto invalid;

    /* Deduplicate parallel switch/conditional edges: PHIs have one value per predecessor. */
    for (size_t block = 0; block < cfg->count; block++)
    {
        const anvil_instr_t *terminator = cfg->blocks[block]->last;
        size_t end = cfg->successor_offsets[block];
        size_t source = cfg->source_offsets[block];
        for (size_t edge = 0; edge < anvil_terminator_successor_count(terminator); edge++)
        {
            size_t target = anvil_opt_cfg_index(cfg, successor_at(terminator, edge));
            if (target == SIZE_MAX)
                goto invalid;

            cfg->source_targets[source++] = target;
            if (cfg->rpo_rank[target] == block)
                continue;

            cfg->rpo_rank[target] = block;
            cfg->successors[end++] = target;
            cfg->predecessor_offsets[target + 1]++;
        }

        cfg->successor_offsets[block + 1] = end;
        cfg->source_offsets[block + 1] = source;
    }

    for (size_t block = 0; block < cfg->count; block++)
    {
        cfg->predecessor_offsets[block + 1] += cfg->predecessor_offsets[block];
        cfg->rpo_rank[block] = SIZE_MAX;
        cfg->rpo[block] = cfg->predecessor_offsets[block];
    }

    for (size_t block = 0; block < cfg->count; block++)
    {
        for (size_t edge = cfg->successor_offsets[block]; edge < cfg->successor_offsets[block + 1]; edge++)
        {
            size_t target = cfg->successors[edge];
            cfg->predecessors[cfg->rpo[target]++] = block;
        }
    }

    size_t *scratch = anvil_ctx_calloc(ctx, cfg->count * 2, sizeof(size_t));
    if (!scratch)
        goto fail;

    cfg->reachable_count = anvil_graph_dominators(cfg->count, cfg->entry, cfg->successor_offsets, cfg->successors, cfg->predecessor_offsets,
                                                  cfg->predecessors, cfg->rpo, cfg->rpo_rank, cfg->idom, scratch);
    size_t tail = cfg->reachable_count;
    for (size_t block = 0; block < cfg->count; block++)
    {
        if (cfg->rpo_rank[block] == SIZE_MAX)
            cfg->rpo[tail++] = block;
    }

    free(scratch);
    cfg->references = anvil_ctx_calloc(ctx, 1, sizeof(*cfg->references));
    if (!cfg->references)
        goto fail;

    *cfg->references = 1;
    func->cfg_cache = anvil_ctx_calloc(ctx, 1, sizeof(*func->cfg_cache));
    if (!func->cfg_cache)
        goto fail;

    *cfg->references = 2;
    *func->cfg_cache = *cfg;
    return true;

invalid:
    anvil_set_error(ctx, ANVIL_ERR_INVALID_OP, "Cannot analyze malformed function CFG");
    goto fail;

overflow:
    anvil_set_error(ctx, ANVIL_ERR_NOMEM, "CFG analysis size overflow");

fail:
    anvil_opt_cfg_destroy(cfg);
    return false;
}
