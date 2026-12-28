#include "loop_utils.h"
#include "opt_utils.h"

#include <stdlib.h>

static bool outside_loop(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_block_t *block)
{
    return !anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, block));
}

static void append_prepared(anvil_block_t *block, anvil_instr_t *instr)
{
    instr->parent = block;
    instr->owner_module = block->owner_module;
    instr->prev = block->last;
    if (block->last)
        block->last->next = instr;
    else
        block->first = instr;

    block->last = instr;
    if (instr->result)
        instr->result->owner_module = block->owner_module;
}

int64_t anvil_opt_constant_step(const anvil_instr_t *step, const anvil_value_t *value)
{
    if (step->num_operands != 2)
        return 0;
    const anvil_value_t *a = step->operands[0], *b = step->operands[1];
    if (step->op == ANVIL_OP_ADD && a == value && b->kind == ANVIL_VAL_CONST_INT)
        return b->data.i;
    if (step->op == ANVIL_OP_ADD && b == value && a->kind == ANVIL_VAL_CONST_INT)
        return a->data.i;
    if (step->op == ANVIL_OP_SUB && a == value && b->kind == ANVIL_VAL_CONST_INT && b->data.i != INT64_MIN)
        return -b->data.i;
    return 0;
}

anvil_block_t *anvil_opt_create_preheader(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop)
{
    size_t header_index = loops->loops[loop].header;
    anvil_block_t *header = cfg->blocks[header_index];
    anvil_func_t *func = header->parent;
    anvil_ctx_t *ctx = func->owner_ctx;
    size_t outside_count = 0;
    for (size_t edge = cfg->predecessor_offsets[header_index]; edge < cfg->predecessor_offsets[header_index + 1]; edge++)
        outside_count += !anvil_loop_contains(loops, loop, cfg->predecessors[edge]);

    if (!outside_count || header == func->entry)
        return NULL;

    size_t phi_count = 0;
    for (anvil_instr_t *phi = header->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
        phi_count++;

    anvil_instr_t **prepared = NULL;
    if (outside_count > 1 && phi_count)
    {
        prepared = anvil_ctx_calloc(ctx, phi_count, sizeof(*prepared));
        if (!prepared)
            return NULL;

        size_t index = 0;
        for (anvil_instr_t *phi = header->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
        {
            anvil_instr_t *incoming = anvil_opt_make_phi(ctx, phi->result->type, outside_count, "loop.entry");
            if (!incoming)
                goto fail;

            prepared[index++] = incoming;
            for (size_t item = 0; item < phi->num_phi_incoming; item++)
            {
                if (outside_loop(cfg, loops, loop, phi->phi_blocks[item]))
                    anvil_opt_phi_append(incoming, phi->operands[item], phi->phi_blocks[item]);
            }
        }
    }

    anvil_instr_t *branch = anvil_instr_create(ctx, ANVIL_OP_BR, ctx->type_void, NULL);
    if (!branch)
        goto fail;

    branch->true_block = header;
    /* The entry edge's line: the first outside predecessor's branch it
     * takes over, which code put in the preheader then continues. */
    for (size_t edge = cfg->predecessor_offsets[header_index]; edge < cfg->predecessor_offsets[header_index + 1]; edge++)
        if (!anvil_loop_contains(loops, loop, cfg->predecessors[edge]) && cfg->blocks[cfg->predecessors[edge]]->last) {
            branch->loc = cfg->blocks[cfg->predecessors[edge]]->last->loc;
            break;
        }

    /* Last potentially failing operation. Everything below commits prepared
     * nodes and shrinks existing PHI arrays without reallocating them. */
    anvil_block_t *preheader = anvil_block_create(func, "loop.preheader");
    if (!preheader)
        goto fail;

    size_t index = 0;
    for (anvil_instr_t *phi = header->first; phi && phi->op == ANVIL_OP_PHI; phi = phi->next)
    {
        anvil_value_t *incoming = NULL;
        size_t retained = 0;
        for (size_t item = 0; item < phi->num_phi_incoming; item++)
        {
            if (outside_loop(cfg, loops, loop, phi->phi_blocks[item]))
            {
                incoming = phi->operands[item];
                continue;
            }

            phi->operands[retained] = phi->operands[item];
            phi->phi_blocks[retained++] = phi->phi_blocks[item];
        }

        if (prepared)
        {
            append_prepared(preheader, prepared[index]);
            incoming = prepared[index++]->result;
        }

        phi->operands[retained] = incoming;
        phi->phi_blocks[retained] = preheader;
        phi->num_phi_incoming = retained + 1;
        phi->num_operands = retained + 1;
    }
    append_prepared(preheader, branch);

    for (size_t edge = cfg->predecessor_offsets[header_index]; edge < cfg->predecessor_offsets[header_index + 1]; edge++)
    {
        size_t predecessor = cfg->predecessors[edge];
        if (!anvil_loop_contains(loops, loop, predecessor))
            anvil_opt_redirect_edge(cfg->blocks[predecessor]->last, header, preheader);
    }

    anvil_func_invalidate_cfg(func);
    free(prepared);
    return preheader;

fail:
    /* Detached instructions remain owned by the context, like other failed
     * builder results; no live block or incoming edge has been modified. */
    free(prepared);
    return NULL;
}

static bool give_preheader(anvil_func_t *func, const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_def_use_t *uses, size_t loop,
                           void *state, bool *failed)
{
    (void)uses;
    (void)state;
    const anvil_loop_info_t *info = &loops->loops[loop];
    if (info->preheader != SIZE_MAX || cfg->blocks[info->header] == func->entry)
        return false;
    /* Some predecessor of the header outside the loop. */
    bool entered = false;
    for (size_t at = cfg->predecessor_offsets[info->header]; at < cfg->predecessor_offsets[info->header + 1]; at++)
        entered |= !anvil_loop_contains(loops, loop, cfg->predecessors[at]);
    if (!entered)
        return false;
    *failed = !anvil_opt_create_preheader(cfg, loops, loop);
    return !*failed;
}

anvil_pass_result_t anvil_opt_ensure_preheaders(anvil_func_t *func)
{
    return anvil_opt_rewrite_loops(func, false, give_preheader, NULL);
}

bool anvil_opt_preheader_needed(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_block_t *block)
{
    size_t index = anvil_opt_cfg_index(cfg, block);
    for (size_t loop = 0; index != SIZE_MAX && loop < loops->count; loop++) {
        if (loops->loops[loop].preheader != index)
            continue;
        size_t entries = cfg->predecessor_offsets[index + 1] - cfg->predecessor_offsets[index];
        if (entries != 1)
            return true;
        size_t from = cfg->predecessors[cfg->predecessor_offsets[index]];
        return cfg->successor_offsets[from + 1] - cfg->successor_offsets[from] != 1;
    }
    return false;
}

bool anvil_opt_exit_copies_needed(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, const anvil_block_t *block)
{
    size_t index = anvil_opt_cfg_index(cfg, block);
    const anvil_block_t *target = block->last ? block->last->true_block : NULL;
    size_t joined = target ? anvil_opt_cfg_index(cfg, target) : SIZE_MAX;
    if (index == SIZE_MAX || joined == SIZE_MAX || !target->first || target->first->op != ANVIL_OP_PHI ||
        cfg->predecessor_offsets[joined + 1] - cfg->predecessor_offsets[joined] < 2)
        return false;
    for (size_t edge = cfg->predecessor_offsets[index]; edge < cfg->predecessor_offsets[index + 1]; edge++) {
        size_t from = cfg->predecessors[edge], loop = loops->innermost[from];
        if (cfg->successor_offsets[from + 1] - cfg->successor_offsets[from] > 1 && loop != SIZE_MAX && !anvil_loop_contains(loops, loop, index))
            return true;
    }
    return false;
}

anvil_pass_result_t anvil_opt_rewrite_loops(anvil_func_t *func, bool def_use, anvil_opt_loop_rewrite_t rewrite, void *state)
{
    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    for (;;) {
        anvil_opt_cfg_t cfg;
        anvil_loop_analysis_t loops;
        anvil_def_use_t uses;
        if (!anvil_opt_cfg_build(func, &cfg))
            return ANVIL_PASS_RUN_ERROR;
        if (!anvil_loop_analysis_build(&cfg, &loops)) {
            anvil_opt_cfg_destroy(&cfg);
            return ANVIL_PASS_RUN_ERROR;
        }
        if (def_use && !anvil_def_use_build(func, &uses)) {
            anvil_loop_analysis_destroy(&loops);
            anvil_opt_cfg_destroy(&cfg);
            return ANVIL_PASS_RUN_ERROR;
        }
        bool rewritten = false, failed = false;
        for (size_t loop = 0; loop < loops.count && !rewritten && !failed; loop++)
            rewritten = rewrite(func, &cfg, &loops, def_use ? &uses : NULL, loop, state, &failed);
        if (def_use)
            anvil_def_use_destroy(&uses);
        anvil_loop_analysis_destroy(&loops);
        anvil_opt_cfg_destroy(&cfg);
        if (failed)
            return ANVIL_PASS_RUN_ERROR;
        if (!rewritten)
            return result;
        anvil_func_invalidate_cfg(func);
        result = ANVIL_PASS_RUN_CHANGED;
    }
}

anvil_pass_result_t anvil_opt_each_loop(anvil_func_t *func, anvil_opt_loop_visit_t visit, void *state)
{
    anvil_opt_cfg_t cfg;
    anvil_loop_analysis_t loops;
    if (!anvil_opt_cfg_build(func, &cfg))
        return ANVIL_PASS_RUN_ERROR;
    if (!anvil_loop_analysis_build(&cfg, &loops)) {
        anvil_opt_cfg_destroy(&cfg);
        return ANVIL_PASS_RUN_ERROR;
    }
    anvil_pass_result_t result = ANVIL_PASS_RUN_UNCHANGED;
    for (size_t loop = 0; loop < loops.count && result != ANVIL_PASS_RUN_ERROR; loop++) {
        anvil_pass_result_t status = visit(func, &cfg, &loops, loop, state);
        if (status != ANVIL_PASS_RUN_UNCHANGED)
            result = status;
    }
    anvil_loop_analysis_destroy(&loops);
    anvil_opt_cfg_destroy(&cfg);
    if (result == ANVIL_PASS_RUN_CHANGED)
        anvil_func_invalidate_cfg(func);
    return result;
}

/* Tuning, not CPU facts (doc/OPTIMIZATION.md, "Unroll Policy", and
 * doc/REVIEW.md R240 for the measurements): UNROLL_FETCH_BUDGET bounds the
 * copies without a loop buffer, which are fetched every iteration anyway
 * (under 200 bytes of code); the copies are made until the loop control is
 * at most 1/UNROLL_CONTROL_SHARE of the iteration and they span
 * UNROLL_SMALL_SPAN instructions, so a cheap control (a counter branch a
 * taken branch leaves no slot after) still unrolls a small body. */
enum { UNROLL_FETCH_BUDGET = 48, UNROLL_CONTROL_SHARE = 8, UNROLL_SMALL_SPAN = 24, UNROLL_SMALLEST_BODY = 2 };

anvil_unroll_policy_t anvil_opt_unroll_policy(anvil_ctx_t *ctx)
{
    anvil_cpu_loop_costs_t costs = anvil_cpu_loop_costs(ctx->cpu_model);
    const anvil_arch_info_t *arch = anvil_ctx_get_arch_info(ctx);
    anvil_unroll_policy_t policy = { .factor_limit = 1 };
    policy.control = arch && arch->counter_branches ? 1 : 2;
    policy.budget = costs.loop_buffer ? costs.loop_buffer : UNROLL_FETCH_BUDGET;
    policy.overhead = policy.control + costs.taken_branch;
    while (policy.factor_limit < ANVIL_OPT_UNROLL_FACTOR_LIMIT && 2 * policy.factor_limit * UNROLL_SMALLEST_BODY + policy.control <= policy.budget)
        policy.factor_limit *= 2;
    return policy;
}

unsigned anvil_opt_unroll_factor(const anvil_unroll_policy_t *policy, unsigned cost)
{
    unsigned factor = 1, share = (UNROLL_CONTROL_SHARE - 1) * policy->overhead;
    unsigned span = share > UNROLL_SMALL_SPAN ? share : UNROLL_SMALL_SPAN;
    while (cost && factor * cost < span && factor < policy->factor_limit && 2 * factor * cost + policy->control <= policy->budget)
        factor *= 2;
    return factor;
}
