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

bool anvil_opt_in_loop(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_value_t *value)
{
    if (value->kind != ANVIL_VAL_INSTR || !value->data.instr || !value->data.instr->parent)
        return false;
    size_t block = anvil_opt_cfg_index(cfg, value->data.instr->parent);
    return block != SIZE_MAX && anvil_loop_contains(loops, loop, block);
}

/* `phi` stepping by a constant from the preheader's value: an integer by
 * an add or a sub of it, a pointer by a GEP of one constant index. */
static bool induction_variable(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, const anvil_opt_counted_loop_t *counted,
                               anvil_instr_t *phi, anvil_opt_loop_iv_t *iv)
{
    if (phi->num_phi_incoming != 2)
        return false;
    size_t back = phi->phi_blocks[0] == counted->body ? 0 : 1;
    if (phi->phi_blocks[back] != counted->body || phi->phi_blocks[1 - back] != counted->preheader || !anvil_opt_in_loop(cfg, loops, loop, phi->operands[back]))
        return false;
    anvil_instr_t *step = phi->operands[back]->data.instr;
    anvil_type_t *type = phi->result->type;
    *iv = (anvil_opt_loop_iv_t){ .phi = phi, .step = step, .start = phi->operands[1 - back] };
    if (step->num_operands != 2)
        return false;
    if (type->kind == ANVIL_TYPE_PTR)
    {
        anvil_type_t *current = step->aux_type;
        anvil_gep_step_t walk;
        const anvil_value_t *index = step->operands[1];
        int64_t bytes;
        if (step->op != ANVIL_OP_GEP || step->operands[0] != phi->result || index->kind != ANVIL_VAL_CONST_INT ||
            !anvil_gep_analyze_step(&current, index, 0, &walk) || !anvil_gep_const_step_offset(&walk, index, &bytes) || !bytes)
            return false;
        /* A step the pointer's width holds as a signed distance: an unsigned index of the top bits set (a step down
         * at run time on a narrow pointer) is a step far up for the analyses. */
        int64_t reach = (int64_t)(UINT64_MAX >> (65 - 8 * type->size));
        if (bytes > reach || bytes < -reach)
            return false;
        iv->element = step->aux_type;
        iv->amount = anvil_opt_extend(anvil_const_int_bits(index), anvil_type_bit_width(index->type), index->type->is_signed);
        iv->bytes = bytes;
        return true;
    }
    if (!anvil_type_is_integer(type) || type->kind == ANVIL_TYPE_I1 || (step->op != ANVIL_OP_ADD && step->op != ANVIL_OP_SUB))
        return false;
    size_t side = step->operands[0] == phi->result ? 1 : 0;
    const anvil_value_t *constant = step->operands[side];
    if (step->operands[1 - side] != phi->result || constant->kind != ANVIL_VAL_CONST_INT || (step->op == ANVIL_OP_SUB && side != 1))
        return false;
    int64_t amount = anvil_opt_sign_extend(anvil_const_int_bits(constant), anvil_type_bit_width(type));
    if (!amount || amount == INT64_MIN)
        return false;
    iv->amount = step->op == ANVIL_OP_SUB ? -amount : amount;
    return true;
}

/* Whether the passes of a loop that runs while `iv stay limit` are known
 * where it starts. */
static bool counts(const anvil_opt_loop_iv_t *iv, anvil_op_t stay, const anvil_value_t *limit)
{
    if (iv->element)
        return stay == ANVIL_OP_CMP_NE || stay == (iv->bytes > 0 ? ANVIL_OP_CMP_ULT : ANVIL_OP_CMP_UGT);
    bool up = iv->amount == 1;
    if (!up && iv->amount != -1)
        return false;
    switch (stay) {
    case ANVIL_OP_CMP_NE:
        return true;
    case ANVIL_OP_CMP_LT: case ANVIL_OP_CMP_ULT:
        return up;
    case ANVIL_OP_CMP_GT: case ANVIL_OP_CMP_UGT:
        return !up;
    case ANVIL_OP_CMP_LE: case ANVIL_OP_CMP_ULE: case ANVIL_OP_CMP_GE: case ANVIL_OP_CMP_UGE: {
        /* One pass more than the strict test, never at the end of the
         * range, where the variable would wrap and the loop not end. */
        unsigned bits = anvil_type_bit_width(iv->phi->result->type);
        bool is_unsigned = stay >= ANVIL_OP_CMP_ULT;
        bool upper = stay == ANVIL_OP_CMP_LE || stay == ANVIL_OP_CMP_ULE;
        int64_t min, max;
        anvil_opt_int_limits(bits, is_unsigned, &min, &max);
        if (upper != up || limit->kind != ANVIL_VAL_CONST_INT)
            return false;
        return anvil_opt_extend(anvil_const_int_bits(limit), bits, !is_unsigned) != (upper ? max : min);
    }
    default:
        return false;
    }
}

bool anvil_opt_counted_loop(const anvil_opt_cfg_t *cfg, const anvil_loop_analysis_t *loops, size_t loop, anvil_opt_counted_loop_t *counted)
{
    const anvil_loop_info_t *info = &loops->loops[loop];
    if (info->member_count != 2 || info->latch_count != 1 || info->exit_edge_count != 1 || info->preheader == SIZE_MAX)
        return false;
    *counted = (anvil_opt_counted_loop_t){ .header = cfg->blocks[info->header], .preheader = cfg->blocks[info->preheader] };
    anvil_instr_t *branch = counted->header->last;
    if (!counted->preheader->last || counted->preheader->last->op != ANVIL_OP_BR || !branch || branch->op != ANVIL_OP_BR_COND ||
        branch->operands[0]->kind != ANVIL_VAL_INSTR)
        return false;
    bool true_stays = anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, branch->true_block));
    counted->body = true_stays ? branch->true_block : branch->false_block;
    counted->exit = true_stays ? branch->false_block : branch->true_block;
    counted->compare = branch->operands[0]->data.instr;
    anvil_instr_t *latch_branch = counted->body->last;
    if (counted->body == counted->header || anvil_loop_contains(loops, loop, anvil_opt_cfg_index(cfg, counted->exit)) ||
        counted->compare->parent != counted->header || counted->compare->num_operands != 2 || !latch_branch || latch_branch->op != ANVIL_OP_BR ||
        latch_branch->true_block != counted->header)
        return false;

    for (anvil_instr_t *instr = counted->header->first; instr != branch; instr = instr->next)
    {
        if (instr->op != ANVIL_OP_PHI) {
            if (!anvil_opt_pure(instr))
                return false;
            continue;
        }
        counted->phi_count++;
        if (counted->iv_count < ANVIL_OPT_LOOP_IV_LIMIT && induction_variable(cfg, loops, loop, counted, instr, &counted->ivs[counted->iv_count]))
            counted->iv_count++;
    }

    /* The tested variable (a pointer through a pointer-wide ptrtoint)
     * against an invariant: mirrored to put the variable first, inverted
     * when the branch stays on false. */
    anvil_fcmp_pred_t pred = counted->compare->fcmp_pred;
    anvil_op_t stay = counted->compare->op;
    if (!true_stays && !anvil_opt_inverse_compare(stay, pred, &stay, &pred))
        return false;
    size_t pointer_size = counted->header->parent->owner_ctx->data_layout.pointer.size;
    for (size_t side = 0; side < 2; side++)
    {
        const anvil_value_t *tested = counted->compare->operands[side];
        anvil_value_t *limit = counted->compare->operands[1 - side];
        const anvil_instr_t *cast = tested->kind == ANVIL_VAL_INSTR ? tested->data.instr : NULL;
        if (cast && cast->op == ANVIL_OP_PTRTOINT && cast->parent == counted->header && tested->type->size == pointer_size)
            tested = cast->operands[0];
        anvil_op_t op = side == 1 ? anvil_op_swapped_compare(stay) : stay;
        if (anvil_opt_in_loop(cfg, loops, loop, limit) || op == ANVIL_OP_NOP)
            continue;
        for (size_t index = 0; index < counted->iv_count; index++)
            if (counted->ivs[index].phi->result == tested && counts(&counted->ivs[index], op, limit)) {
                counted->tested = index;
                counted->stay = op;
                counted->limit = limit;
                return true;
            }
    }
    return false;
}

anvil_value_t *anvil_opt_unsigned_as(anvil_ctx_t *ctx, anvil_value_t *value, anvil_type_t *type, anvil_instr_t **made, size_t *count)
{
    if (anvil_types_equal(value->type, type))
        return value;
    anvil_op_t op = type->size > value->type->size ? ANVIL_OP_ZEXT : type->size < value->type->size ? ANVIL_OP_TRUNC : ANVIL_OP_BITCAST;
    anvil_instr_t *cast = anvil_opt_make_instr(ctx, op, type, value, NULL, "count");
    if (!cast)
        return NULL;
    made[(*count)++] = cast;
    return cast->result;
}

/* A pointer (a data global included) or a pointer-wide integer as the
 * pointer-wide unsigned integer. */
static anvil_value_t *address_bits(anvil_ctx_t *ctx, anvil_value_t *value, anvil_instr_t **made, size_t *count)
{
    anvil_type_t *bits = anvil_opt_address_integer(ctx, false);
    if (value->type->kind != ANVIL_TYPE_PTR && value->kind != ANVIL_VAL_GLOBAL)
        return anvil_opt_unsigned_as(ctx, value, bits, made, count);
    anvil_type_t *byte = anvil_type_u8(ctx);
    anvil_type_t *bytes = byte ? anvil_type_ptr(ctx, byte) : NULL;
    if (value->kind == ANVIL_VAL_GLOBAL && !(value = bytes ? anvil_opt_global_bytes(value, bytes) : NULL))
        return NULL;
    anvil_instr_t *cast = anvil_opt_make_instr(ctx, ANVIL_OP_PTRTOINT, bits, value, NULL, "count.address");
    if (!cast)
        return NULL;
    made[(*count)++] = cast;
    return cast->result;
}

/* `left op right`; x - 0 and 0 + x need no instruction. */
static anvil_value_t *binary(anvil_ctx_t *ctx, anvil_op_t op, anvil_type_t *type, anvil_value_t *left, anvil_value_t *right, anvil_instr_t **made,
                             size_t *count)
{
    if (left && right && (op == ANVIL_OP_SUB || op == ANVIL_OP_ADD) && anvil_opt_is_zero(right))
        return left;
    if (left && right && op == ANVIL_OP_ADD && anvil_opt_is_zero(left))
        return right;
    anvil_instr_t *instr = left && right ? anvil_opt_make_binary(ctx, op, type, left, right, "count") : NULL;
    if (!instr)
        return NULL;
    made[(*count)++] = instr;
    return instr->result;
}

anvil_value_t *anvil_opt_counted_trips(anvil_ctx_t *ctx, const anvil_opt_counted_loop_t *counted, anvil_instr_t **made, size_t *count)
{
    const anvil_opt_loop_iv_t *iv = &counted->ivs[counted->tested];
    anvil_op_t stay = counted->stay;
    anvil_value_t *start = iv->start, *limit = counted->limit;
    bool up = iv->element ? iv->bytes > 0 : iv->amount > 0;
    uint64_t magnitude = 1;
    if (iv->element) {
        magnitude = up ? (uint64_t)iv->bytes : -(uint64_t)iv->bytes;
        if (!(start = address_bits(ctx, start, made, count)) || !(limit = address_bits(ctx, limit, made, count)))
            return NULL;
    }
    anvil_type_t *type = start->type;
    bool bounded = stay != ANVIL_OP_CMP_NE;
    bool inclusive = stay == ANVIL_OP_CMP_LE || stay == ANVIL_OP_CMP_ULE || stay == ANVIL_OP_CMP_GE || stay == ANVIL_OP_CMP_UGE;
    anvil_value_t *passes = up ? binary(ctx, ANVIL_OP_SUB, type, limit, start, made, count) : binary(ctx, ANVIL_OP_SUB, type, start, limit, made, count);
    /* p u< e stepping s bytes makes ceil((e - p) / s) passes. */
    if (inclusive || (bounded && magnitude > 1))
        passes = binary(ctx, ANVIL_OP_ADD, type, passes, anvil_opt_make_const_int(ctx, type, inclusive ? 1 : (int64_t)(magnitude - 1)), made, count);
    int shift;
    if (passes && magnitude > 1) {
        bool power = anvil_opt_power_of_two_bits(magnitude, &shift);
        anvil_value_t *divisor = anvil_opt_make_const_int(ctx, type, power ? shift : (int64_t)magnitude);
        anvil_instr_t *divide = divisor ? anvil_opt_make_binary(ctx, power ? ANVIL_OP_SHR : ANVIL_OP_UDIV, type, passes, divisor, "count") : NULL;
        if (!divide)
            return NULL;
        /* p != e: the distance is a multiple of the step. */
        divide->no_wrap = !power && !bounded;
        made[(*count)++] = divide;
        passes = divide->result;
    }
    /* 0 u< n (n u> 0) fails only for n = 0, which makes no pass either way. */
    bool from_zero = (stay == ANVIL_OP_CMP_ULT && anvil_opt_is_zero(start)) || (stay == ANVIL_OP_CMP_UGT && anvil_opt_is_zero(limit));
    if (!passes || !bounded || from_zero)
        return passes;
    anvil_value_t *enters = binary(ctx, stay, ctx->type_i1, start, limit, made, count);
    anvil_value_t *zero = anvil_opt_make_const_int(ctx, type, 0);
    anvil_instr_t *select = enters && zero ? anvil_instr_create(ctx, ANVIL_OP_SELECT, type, "count") : NULL;
    if (!select || !anvil_instr_add_operand(select, enters) || !anvil_instr_add_operand(select, passes) || !anvil_instr_add_operand(select, zero))
        return NULL;
    made[(*count)++] = select;
    return select->result;
}

anvil_value_t *anvil_opt_iv_after(anvil_ctx_t *ctx, const anvil_opt_loop_iv_t *iv, anvil_value_t *passes, anvil_instr_t **made, size_t *count)
{
    /* A pointer moves by a signed index of `amount` elements per pass (an unsigned one would be a GEP far above
     * the base for the analyses and the verifier); an integer goes down by |amount| per pass. */
    anvil_type_t *type = iv->element ? anvil_opt_address_integer(ctx, true) : iv->phi->result->type;
    anvil_value_t *steps = anvil_opt_unsigned_as(ctx, passes, type, made, count);
    bool down = !iv->element && iv->amount < 0;
    int64_t factor = down ? -iv->amount : iv->amount;
    if (steps && factor != 1)
        steps = binary(ctx, ANVIL_OP_MUL, type, steps, anvil_opt_make_const_int(ctx, type, factor), made, count);
    if (!steps)
        return NULL;
    if (!iv->element)
        return binary(ctx, down ? ANVIL_OP_SUB : ANVIL_OP_ADD, type, iv->start, steps, made, count);
    anvil_instr_t *address = anvil_opt_make_instr(ctx, ANVIL_OP_GEP, iv->phi->result->type, iv->start, steps, "iv.end");
    if (!address)
        return NULL;
    address->aux_type = iv->element;
    made[(*count)++] = address;
    return address->result;
}
