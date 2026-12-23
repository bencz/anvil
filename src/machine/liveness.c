#include "machine_internal.h"

#include <stdlib.h>
#include <string.h>

void anvil_mir_cfg_destroy(anvil_mir_cfg_t *cfg)
{
    free(cfg->successor_offsets);
    free(cfg->predecessor_offsets);
    free(cfg->successors);
    free(cfg->predecessors);
    memset(cfg, 0, sizeof(*cfg));
}

static bool build_edges(const anvil_mir_func_t *func, anvil_mir_cfg_t *edges)
{
    size_t blocks = func->num_blocks;
    if (blocks == SIZE_MAX || blocks + 1 > SIZE_MAX / sizeof(size_t))
        return false;

    edges->successor_offsets = calloc(blocks + 1, sizeof(size_t));
    edges->predecessor_offsets = calloc(blocks + 1, sizeof(size_t));
    if (!edges->successor_offsets || !edges->predecessor_offsets)
        return false;

    size_t count = 0;
    for (size_t index = 0; index < func->num_instrs; index++)
    {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->block >= blocks)
            return false;

        const anvil_mir_block_t targets[] = { instr->true_block, instr->false_block };
        for (size_t edge = 0; edge < 2; edge++)
        {
            if (targets[edge] == ANVIL_MIR_NO_BLOCK)
                continue;

            if (targets[edge] >= blocks || count == SIZE_MAX / sizeof(size_t))
                return false;

            edges->successor_offsets[instr->block + 1]++;
            edges->predecessor_offsets[targets[edge] + 1]++;
            count++;
        }
    }

    for (size_t block = 0; block < blocks; block++)
    {
        edges->successor_offsets[block + 1] += edges->successor_offsets[block];
        edges->predecessor_offsets[block + 1] += edges->predecessor_offsets[block];
    }

    edges->successors = calloc(count ? count : 1, sizeof(size_t));
    edges->predecessors = calloc(count ? count : 1, sizeof(size_t));
    size_t *next_successor = calloc(blocks, sizeof(size_t));
    size_t *next_predecessor = calloc(blocks, sizeof(size_t));
    if (!edges->successors || !edges->predecessors || !next_successor || !next_predecessor)
    {
        free(next_successor);
        free(next_predecessor);
        return false;
    }

    for (size_t index = 0; index < func->num_instrs; index++)
    {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        const anvil_mir_block_t targets[] = { instr->true_block, instr->false_block };
        for (size_t edge = 0; edge < 2; edge++)
        {
            size_t target = targets[edge];
            if (target == ANVIL_MIR_NO_BLOCK)
                continue;

            size_t successor = edges->successor_offsets[instr->block] + next_successor[instr->block]++;
            size_t predecessor = edges->predecessor_offsets[target] + next_predecessor[target]++;
            edges->successors[successor] = target;
            edges->predecessors[predecessor] = instr->block;
        }
    }

    free(next_successor);
    free(next_predecessor);
    return true;
}

bool anvil_mir_cfg_build(const anvil_mir_func_t *func, anvil_mir_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    if (build_edges(func, cfg))
        return true;
    anvil_mir_cfg_destroy(cfg);
    return false;
}

void anvil_mir_liveness_destroy(anvil_mir_liveness_t *result)
{
    if (!result)
        return;

    free(result->live_in);
    free(result->live_out);
    free(result->first_instr);
    free(result->last_instr);
    memset(result, 0, sizeof(*result));
}

bool anvil_mir_compute_liveness(const anvil_mir_func_t *func, anvil_mir_liveness_t *result)
{
    if (!func || !result)
        return false;

    memset(result, 0, sizeof(*result));
    size_t blocks = func->num_blocks;
    size_t words = func->num_vregs / 64 + (func->num_vregs % 64 != 0);
    if (blocks == 0 || words == 0)
        return true;

    if (blocks > SIZE_MAX / words || blocks * words > SIZE_MAX / sizeof(uint64_t) || blocks > SIZE_MAX / sizeof(size_t))
        return false;

    size_t cells = blocks * words;
    uint64_t *use = calloc(cells, sizeof(*use));
    uint64_t *def = calloc(cells, sizeof(*def));
    bool *queued = calloc(blocks, sizeof(*queued));
    size_t *queue = calloc(blocks, sizeof(*queue));
    anvil_mir_cfg_t edges = { 0 };
    result->words_per_block = words;
    result->live_in = calloc(cells, sizeof(uint64_t));
    result->live_out = calloc(cells, sizeof(uint64_t));
    result->first_instr = calloc(blocks, sizeof(size_t));
    result->last_instr = calloc(blocks, sizeof(size_t));
    bool ok = false;
    if (!use || !def || !queued || !queue || !result->live_in || !result->live_out || !result->first_instr || !result->last_instr)
        goto cleanup;

    if (!anvil_mir_cfg_build(func, &edges))
        goto cleanup;

    for (size_t block = 0; block < blocks; block++)
    {
        result->first_instr[block] = SIZE_MAX;
        queue[block] = blocks - block - 1;
        queued[block] = true;
    }

    for (size_t index = 0; index < func->num_instrs; index++)
    {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        size_t block = instr->block;
        size_t row = block * words;
        if (result->first_instr[block] == SIZE_MAX)
            result->first_instr[block] = index;

        result->last_instr[block] = index;
        for (size_t operand = 0; operand < instr->num_uses; operand++)
        {
            anvil_mir_vreg_t value = instr->uses[operand];
            if (!anvil_mir_valid_vreg(func, value))
                goto cleanup;

            uint64_t bit = UINT64_C(1) << (value % 64);
            size_t cell = row + value / 64;
            use[cell] |= bit & ~def[cell];
        }

        if (instr->def != ANVIL_MIR_NO_VREG)
        {
            if (!anvil_mir_valid_vreg(func, instr->def))
                goto cleanup;

            def[row + instr->def / 64] |= UINT64_C(1) << (instr->def % 64);
        }
    }

    size_t head = 0;
    size_t tail = 0;
    size_t pending = blocks;
    while (pending)
    {
        size_t block = queue[head];
        head = (head + 1) % blocks;
        pending--;
        queued[block] = false;
        bool changed = false;
        size_t row = block * words;

        for (size_t word = 0; word < words; word++)
        {
            uint64_t out = 0;
            for (size_t edge = edges.successor_offsets[block]; edge < edges.successor_offsets[block + 1]; edge++)
                out |= result->live_in[edges.successors[edge] * words + word];

            uint64_t in = use[row + word] | (out & ~def[row + word]);
            changed |= in != result->live_in[row + word];
            result->live_in[row + word] = in;
            result->live_out[row + word] = out;
        }

        if (!changed)
            continue;

        for (size_t edge = edges.predecessor_offsets[block]; edge < edges.predecessor_offsets[block + 1]; edge++)
        {
            size_t predecessor = edges.predecessors[edge];
            if (queued[predecessor])
                continue;

            queue[tail] = predecessor;
            tail = (tail + 1) % blocks;
            pending++;
            queued[predecessor] = true;
        }
    }

    ok = true;

cleanup:
    free(use);
    free(def);
    free(queued);
    free(queue);
    anvil_mir_cfg_destroy(&edges);
    if (!ok)
        anvil_mir_liveness_destroy(result);

    return ok;
}

static size_t class_members(const uint64_t *live, const uint64_t *members, size_t words)
{
    size_t count = 0;
    for (size_t word = 0; word < words; word++) {
        for (uint64_t bits = live[word] & members[word]; bits; bits &= bits - 1)
            count++;
    }
    return count;
}

size_t *anvil_mir_class_pressure(const anvil_mir_func_t *func, anvil_mir_reg_class_t reg_class)
{
    if (!func)
        return NULL;
    size_t instrs = func->num_instrs, blocks = func->num_blocks;
    anvil_mir_liveness_t liveness = {0};
    bool computed = anvil_mir_compute_liveness(func, &liveness);
    size_t words = liveness.words_per_block;
    size_t *held = calloc(instrs ? instrs : 1, sizeof(*held));
    size_t *order = calloc(instrs ? instrs : 1, sizeof(*order));
    size_t *start = calloc(blocks + 1, sizeof(*start));
    uint64_t *live = calloc(words ? words : 1, sizeof(*live));
    uint64_t *members = calloc(words ? words : 1, sizeof(*members));
    bool ok = computed && held && order && start && live && members;
    for (size_t value = 0; ok && value < func->num_vregs; value++) {
        if (func->vregs[value].reg_class == reg_class && !func->vregs[value].registerless)
            members[value / 64] |= UINT64_C(1) << (value % 64);
    }
    /* Each block's instructions in order (a block's need not be
     * contiguous), walked backward from what lives out of it; filling
     * `order` leaves start[b] at block b's end, so block b begins at
     * start[b - 1]. */
    for (size_t index = 0; ok && index < instrs; index++)
        start[func->instrs[index].block + 1]++;
    for (size_t block = 0; ok && block < blocks; block++)
        start[block + 1] += start[block];
    for (size_t index = 0, *next = start; ok && index < instrs; index++)
        order[next[func->instrs[index].block]++] = index;
    for (size_t block = blocks; ok && words && block-- > 0;) {
        size_t first = block ? start[block - 1] : 0;
        memcpy(live, liveness.live_out + block * words, words * sizeof(*live));
        /* The class's live values, counted once per block and then kept
         * as each instruction's definition leaves and its uses enter. */
        size_t count = class_members(live, members, words);
        for (size_t k = start[block]; k-- > first;) {
            const anvil_mir_instr_t *instr = &func->instrs[order[k]];
            bool defines = instr->def < func->num_vregs;
            bool member_def = defines && (members[instr->def / 64] >> (instr->def % 64) & 1);
            if (defines && (live[instr->def / 64] >> (instr->def % 64) & 1)) {
                live[instr->def / 64] &= ~(UINT64_C(1) << (instr->def % 64));
                count -= member_def;
            }
            for (size_t use = 0; use < instr->num_uses; use++) {
                anvil_mir_vreg_t value = instr->uses[use];
                if (value >= func->num_vregs || (live[value / 64] >> (value % 64) & 1))
                    continue;
                live[value / 64] |= UINT64_C(1) << (value % 64);
                count += members[value / 64] >> (value % 64) & 1;
            }
            bool counted_def = member_def && !(live[instr->def / 64] >> (instr->def % 64) & 1);
            held[order[k]] = count + (counted_def ? 1 : 0);
        }
    }
    anvil_mir_liveness_destroy(&liveness);
    free(order);
    free(start);
    free(live);
    free(members);
    if (!ok) {
        free(held);
        return NULL;
    }
    return held;
}

bool anvil_mir_dominance_build(const anvil_mir_func_t *func, const anvil_mir_cfg_t *cfg, anvil_mir_dominance_t *dom)
{
    memset(dom, 0, sizeof(*dom));
    size_t blocks = func->num_blocks;
    if (!blocks)
        return true;

    dom->rpo = malloc(blocks * sizeof(size_t));
    dom->rank = malloc(blocks * sizeof(size_t));
    dom->idom = malloc(blocks * sizeof(size_t));
    size_t *scratch = malloc(2 * blocks * sizeof(size_t));
    bool ok = dom->rpo && dom->rank && dom->idom && scratch;
    if (ok)
        dom->reachable = anvil_graph_dominators(blocks, 0, cfg->successor_offsets, cfg->successors, cfg->predecessor_offsets, cfg->predecessors,
                                                dom->rpo, dom->rank, dom->idom, scratch);
    free(scratch);
    if (!ok)
        anvil_mir_dominance_destroy(dom);
    return ok;
}

void anvil_mir_dominance_destroy(anvil_mir_dominance_t *dom)
{
    free(dom->rpo);
    free(dom->rank);
    free(dom->idom);
    memset(dom, 0, sizeof(*dom));
}

void anvil_mir_loops_destroy(anvil_mir_natural_loops_t *loops)
{
    anvil_mir_cfg_destroy(&loops->cfg);
    anvil_mir_dominance_destroy(&loops->dom);
    anvil_loop_analysis_destroy(&loops->loops);
    free(loops->hot);
    memset(loops, 0, sizeof(*loops));
}

static anvil_graph_t mir_loops_graph(const anvil_mir_natural_loops_t *loops, size_t blocks)
{
    return (anvil_graph_t){blocks, 0, loops->cfg.successor_offsets, loops->cfg.successors, loops->cfg.predecessor_offsets, loops->cfg.predecessors,
                           loops->dom.rpo, loops->dom.reachable, loops->dom.rank, loops->dom.idom};
}

bool anvil_mir_loops_build(const anvil_mir_func_t *func, anvil_mir_natural_loops_t *loops)
{
    memset(loops, 0, sizeof(*loops));
    size_t blocks = func->num_blocks;
    if (!blocks)
        return true;

    if (!anvil_mir_cfg_build(func, &loops->cfg) || !anvil_mir_dominance_build(func, &loops->cfg, &loops->dom))
    {
        anvil_mir_loops_destroy(loops);
        return false;
    }

    anvil_graph_t graph = mir_loops_graph(loops, blocks);
    loops->hot = anvil_graph_loop_analysis(NULL, &graph, &loops->loops) ? calloc(loops->loops.count ? loops->loops.count : 1, sizeof(bool)) : NULL;
    if (!loops->hot)
    {
        anvil_mir_loops_destroy(loops);
        return false;
    }

    for (size_t loop = 0; loop < loops->loops.count; loop++)
    {
        size_t header = loops->loops.loops[loop].header;
        for (size_t edge = loops->cfg.predecessor_offsets[header]; edge < loops->cfg.predecessor_offsets[header + 1]; edge++)
        {
            size_t latch = loops->cfg.predecessors[edge];
            if (anvil_loop_contains(&loops->loops, loop, latch) && !func->blocks[latch].cold)
                loops->hot[loop] = true;
        }
    }

    return true;
}

size_t anvil_mir_hot_loop_of(const anvil_mir_natural_loops_t *loops, size_t block)
{
    size_t loop = loops->loops.innermost[block];
    while (loop != SIZE_MAX && !loops->hot[loop])
        loop = loops->loops.loops[loop].parent;
    return loop;
}

uint64_t *anvil_mir_block_frequencies(const anvil_mir_func_t *func, const anvil_mir_natural_loops_t *loops)
{
    size_t blocks = func->num_blocks;
    if (!blocks)
        return anvil_mir_calloc(func, 1, sizeof(uint64_t));
    size_t edges = loops->cfg.successor_offsets[blocks];
    uint32_t *probability = anvil_mir_calloc(func, edges ? edges : 1, sizeof(*probability));
    size_t *next = anvil_mir_calloc(func, blocks, sizeof(*next));
    uint64_t *frequency = anvil_mir_calloc(func, blocks, sizeof(*frequency));
    bool ok = probability && next && frequency;
    /* The edges in the order the block graph lists them: each branch's
     * targets, true then false, in instruction order. */
    for (size_t index = 0; ok && index < func->num_instrs; index++) {
        const anvil_mir_instr_t *instr = &func->instrs[index];
        if (instr->true_block != ANVIL_MIR_NO_BLOCK)
            probability[loops->cfg.successor_offsets[instr->block] + next[instr->block]++] = anvil_mir_successor_probability(func, index, 0);
        if (instr->false_block != ANVIL_MIR_NO_BLOCK)
            probability[loops->cfg.successor_offsets[instr->block] + next[instr->block]++] = anvil_mir_successor_probability(func, index, 1);
    }
    anvil_graph_t graph = mir_loops_graph(loops, blocks);
    ok = ok && anvil_graph_block_frequencies(NULL, &graph, &loops->loops, probability, frequency);
    free(probability);
    free(next);
    if (!ok) {
        free(frequency);
        return NULL;
    }
    return frequency;
}

anvil_mir_natural_loops_t *anvil_mir_natural_loops_create(const anvil_mir_func_t *func)
{
    anvil_mir_natural_loops_t *loops = func ? malloc(sizeof(*loops)) : NULL;
    if (loops && !anvil_mir_loops_build(func, loops))
    {
        free(loops);
        return NULL;
    }
    return loops;
}

void anvil_mir_natural_loops_destroy(anvil_mir_natural_loops_t *loops)
{
    if (!loops)
        return;
    anvil_mir_loops_destroy(loops);
    free(loops);
}

size_t anvil_mir_natural_loop_of_header(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t header)
{
    return loops && header < loops->loops.block_count ? loops->loops.loop_of_header[header] : SIZE_MAX;
}

size_t anvil_mir_natural_loop_innermost(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t block)
{
    return loops && block < loops->loops.block_count ? loops->loops.innermost[block] : SIZE_MAX;
}

anvil_mir_block_t anvil_mir_natural_loop_header(const anvil_mir_natural_loops_t *loops, size_t loop)
{
    return loops && loop < loops->loops.count ? (anvil_mir_block_t)loops->loops.loops[loop].header : ANVIL_MIR_NO_BLOCK;
}

const size_t *anvil_mir_natural_loops_successors(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t block, size_t *count)
{
    *count = 0;
    if (!loops || block >= loops->loops.block_count)
        return NULL;
    *count = loops->cfg.successor_offsets[block + 1] - loops->cfg.successor_offsets[block];
    return &loops->cfg.successors[loops->cfg.successor_offsets[block]];
}

const size_t *anvil_mir_natural_loops_predecessors(const anvil_mir_natural_loops_t *loops, anvil_mir_block_t block, size_t *count)
{
    *count = 0;
    if (!loops || block >= loops->loops.block_count)
        return NULL;
    *count = loops->cfg.predecessor_offsets[block + 1] - loops->cfg.predecessor_offsets[block];
    return &loops->cfg.predecessors[loops->cfg.predecessor_offsets[block]];
}

bool anvil_mir_natural_loop_contains(const anvil_mir_natural_loops_t *loops, size_t loop, anvil_mir_block_t block)
{
    return loops && anvil_loop_contains(&loops->loops, loop, block);
}
